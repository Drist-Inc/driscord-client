#include "activities/cef/CefActivityRuntime.h"

#if defined(DRISCORD_CEF_ACTIVITIES)
#include "activities/cef/ActivityVideoFrame.h"
#include "activities/cef/CefActivityRuntime_p.h"
#include "config.hpp"

#include "include/cef_client.h"
#include "include/cef_frame.h"
#include "include/cef_process_message.h"
#include "include/cef_request_context.h"
#include "include/cef_request_context_handler.h"
#include "include/cef_shared_memory_region.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QMap>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSGSimpleTextureNode>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#if defined(Q_OS_WIN)
#include <QtCore/qt_windows.h>
#endif

#include <cstring>
#include <memory>
#include <string>
#include <utility>

namespace {
#if defined(Q_OS_LINUX)
    class SmokeFrameItem final : public QQuickItem {
    public:
        explicit SmokeFrameItem(QQuickItem* parent)
            : QQuickItem(parent) {
            setFlag(ItemHasContents);
        }
        void setFrame(QImage image, std::shared_ptr<const CefActivityGpuFrame> gpu = {}) {
            image_ = std::move(image);
            gpu_ = std::move(gpu);
            ++revision;
            update();
        }
        quint64 revision = 0;
        QString error;

    protected:
        QSGNode* updatePaintNode(QSGNode* previous, UpdatePaintNodeData*) override {
            struct Node final : QSGSimpleTextureNode {
                quint64 revision = 0;
                std::unique_ptr<CefActivityGpuTexture> lease;
            };
            auto* node = static_cast<Node*>(previous);
            if (!gpu_ && image_.isNull()) {
                delete node;
                return nullptr;
            }
            if (!node)
                node = new Node;
            if (node->revision != revision) {
                std::unique_ptr<CefActivityGpuTexture> lease;
                QSGTexture* texture = nullptr;
                if (gpu_) {
                    auto imported = gpu_->import(window());
                    if (!imported) {
                        QMetaObject::invokeMethod(this, [this, message = imported.error()] { error = message; });
                        delete node;
                        return nullptr;
                    }
                    lease = std::move(*imported);
                    texture = lease->texture();
                } else if (!image_.isNull()) {
                    texture = window()->createTextureFromImage(image_);
                } else {
                    delete node;
                    return nullptr;
                }
                node->setTexture(texture);
                node->lease = std::move(lease);
                node->setOwnsTexture(!gpu_);
                node->revision = revision;
            }
            node->setRect(boundingRect());
            return node;
        }

    private:
        QImage image_;
        std::shared_ptr<const CefActivityGpuFrame> gpu_;
    };
#endif

    class SmokeBrowser final
        : public CefClient
        , public CefLifeSpanHandler
        , public CefDisplayHandler
        , public CefRenderHandler {
    public:
        explicit SmokeBrowser(std::function<void(bool)> completed, std::shared_ptr<QTcpServer> fixture)
            : completed_(std::move(completed))
            , fixture_(std::move(fixture))
            , finishRetryTimer_(std::make_unique<QTimer>())
#if defined(Q_OS_LINUX)
            , gpuRetryTimer_(std::make_unique<QTimer>())
#endif
        {
            finishRetryTimer_->setSingleShot(true);
            finishRetryTimer_->setInterval(100);
            QObject::connect(finishRetryTimer_.get(), &QTimer::timeout, finishRetryTimer_.get(), [this] {
                if (!closing_)
                    finish();
            });
#if defined(Q_OS_LINUX)
            gpuRetryTimer_->setSingleShot(true);
            gpuRetryTimer_->setInterval(driscord::client_config::kCefGpuRetryInterval);
            QObject::connect(gpuRetryTimer_.get(), &QTimer::timeout, gpuRetryTimer_.get(), [this] {
                if (!closing_ && activeBrowser_)
                    activeBrowser_->GetHost()->Invalidate(PET_VIEW);
            });
            if (QQuickWindow::graphicsApi() == QSGRendererInterface::OpenGL) {
                frameWindow_ = std::make_unique<QQuickWindow>();
                frameWindow_->resize(viewWidth_, viewHeight_);
                frameItem_ = new SmokeFrameItem(frameWindow_->contentItem());
                frameItem_->setSize(QSizeF(viewWidth_, viewHeight_));
                QObject::connect(
                    frameWindow_.get(),
                    &QQuickWindow::frameSwapped,
                    frameWindow_.get(),
                    [this] {
                        if (closing_ || pixelsVerified_ || !documentReady_ || frames_ == 0 ||
                            checkedRevision_ == frameItem_->revision)
                            return;
                        checkedRevision_ = frameItem_->revision;
                        if (!frameItem_->error.isEmpty()) {
                            qCritical() << "[cef-activities] smoke GPU import failed:" << frameItem_->error;
                            fail();
                            return;
                        }
                        const auto image = frameWindow_->grabWindow();
                        if (image.isNull())
                            return;
                        const auto scale = frameWindow_->devicePixelRatio();
                        const auto background = image.pixelColor(qRound(16 * scale), qRound(48 * scale));
                        const auto margin = image.pixelColor(qRound(112 * scale), qRound(48 * scale));
                        const auto control = image.pixelColor(qRound(80 * scale), qRound(4 * scale));
                        if (background.green() < 240 || background.red() > 10 || background.blue() > 10 ||
                            margin.red() < 240 || margin.green() < 240 || margin.blue() < 240 || control.red() < 240 ||
                            control.green() > 10 || control.blue() > 10)
                            return;
                        pixelsVerified_ = true;
                        qInfo() << "[cef-activities] Qt scene composition pixels verified; GPU paints" << gpuPaints_
                                << "CPU paints" << cpuPaints_;
                        finish();
                    },
                    Qt::QueuedConnection);
                frameWindow_->show();
            }
#endif
        }
        CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
        CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
        CefRefPtr<CefRenderHandler> GetRenderHandler() override { return this; }
        bool OnConsoleMessage(CefRefPtr<CefBrowser>,
                              cef_log_severity_t,
                              const CefString& message,
                              const CefString&,
                              int) override {
            if (message.ToString().starts_with("driscord-cef-gpu:"))
                qInfo() << "[cef-activities]" << QString::fromStdString(message.ToString());
            return false;
        }
        void GetViewRect(CefRefPtr<CefBrowser>, CefRect& rect) override {
            rect = CefRect(0, 0, viewWidth_, viewHeight_);
        }
        void OnPaint(CefRefPtr<CefBrowser> browser,
                     PaintElementType type,
                     const RectList&,
                     const void* pixels,
                     int width,
                     int height) override {
            if (closing_ || type != PET_VIEW)
                return;
#if defined(Q_OS_LINUX)
            ++cpuPaints_;
            if (frameItem_)
                frameItem_->setFrame(
                    QImage(static_cast<const uchar*>(pixels), width, height, QImage::Format_ARGB32_Premultiplied)
                        .copy());
#else
            Q_UNUSED(pixels);
#endif
            if (frameReady_)
                return;
            frameReady_ = width > 0 && height > 0;
            qInfo() << "[cef-activities] smoke frame" << width << height;
            startInput(browser);
        }
#if defined(Q_OS_LINUX)
        void OnAcceleratedPaint(CefRefPtr<CefBrowser> browser,
                                PaintElementType type,
                                const RectList&,
                                const CefAcceleratedPaintInfo& info) override {
            if (closing_ || type != PET_VIEW)
                return;
            const auto& rect = info.extra.visible_rect;
            auto frame = copyCefActivityGpuFrame(
                const_cast<cef_accelerated_paint_info_t*>(static_cast<const cef_accelerated_paint_info_t*>(&info)),
                QRect(rect.x, rect.y, rect.width, rect.height));
            if (!frame) {
                qCritical() << "[cef-activities] smoke DMA-BUF copy failed:" << frame.error();
                fail();
                return;
            }
            if (!*frame) {
                scheduleGpuRetry(std::move(browser));
                return;
            }
            if (gpuRetryTimer_)
                gpuRetryTimer_->stop();
            ++gpuPaints_;
            if (frameItem_)
                frameItem_->setFrame({}, std::move(*frame));
            if (!frameReady_) {
                frameReady_ = true;
                qInfo() << "[cef-activities] smoke DMA-BUF GPU frame" << rect.width << rect.height;
                startInput(browser);
            }
        }
        void scheduleGpuRetry(CefRefPtr<CefBrowser> browser) {
            if (closing_)
                return;
            activeBrowser_ = std::move(browser);
            if (gpuRetryTimer_ && !gpuRetryTimer_->isActive())
                gpuRetryTimer_->start();
        }
        bool gpuRetryActive() const { return gpuRetryTimer_ && gpuRetryTimer_->isActive(); }
#endif
        void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
            qInfo() << "[cef-activities] smoke browser created";
            activeBrowser_ = browser;
            registerCefActivityBrowser(browser);
            if (!cefActivitiesReady())
                return;
            browser->GetHost()->NotifyScreenInfoChanged();
            browser->GetHost()->WasResized();
            browser->GetHost()->WasHidden(false);
        }
        void OnBeforeClose(CefRefPtr<CefBrowser> browser) override {
            // CEF may release the client on a worker thread after this UI callback.
            // Cancel UI-thread retry timers and release the browser reference first.
            closing_ = true;
            if (finishRetryTimer_) {
                finishRetryTimer_->stop();
                finishRetryTimer_.reset();
            }
#if defined(Q_OS_LINUX)
            if (gpuRetryTimer_) {
                gpuRetryTimer_->stop();
                gpuRetryTimer_.reset();
            }
            frameItem_ = nullptr;
            frameWindow_.reset();
#endif
            activeBrowser_ = nullptr;
            fixture_.reset();
            unregisterCefActivityBrowser(browser);
        }
        void OnTitleChange(CefRefPtr<CefBrowser> browser, const CefString& title) override {
            if (closing_)
                return;
            qInfo() << "[cef-activities] smoke DOM stage" << QString::fromStdString(title.ToString());
            if (title == "driscord-cef-error") {
                fail();
            } else if (title == "driscord-cef-ready") {
                documentReady_ = true;
                startInput(browser);
            } else if (title == "driscord-cef-control-click" && phase_ == Phase::ControlClick) {
                phase_ = Phase::VideoClick;
                click(browser, 16, 48);
            } else if (title == "driscord-cef-video-click" && phase_ == Phase::VideoClick) {
                phase_ = Phase::Complete;
                if (stream_ == 4)
                    startVideo(browser->GetMainFrame(), 4, 15);
                finish();
            } else if (title == "driscord-cef-portal-failed") {
                fail();
            } else if (title.ToString().starts_with("driscord-cef-quality-failed")) {
                fail();
            } else if (title == "driscord-cef-quality-ready") {
                qInfo() << "[cef-activities] Shaka decoded resolution handoff and cached ranges verified";
                qualityReady_ = true;
                finish();
            } else if (title == "driscord-cef-portal-restored" && portalTesting_) {
                qInfo()
                    << "[cef-activities] SDK video-only portal, CSP stylesheet and live source restoration verified";
                browser->GetHost()->WasHidden(true);
                startStaticVisual(browser->GetMainFrame());
            }
        }
        bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                      CefRefPtr<CefFrame> frame,
                                      CefProcessId source,
                                      CefRefPtr<CefProcessMessage> message) override {
            if (closing_ || source != PID_RENDERER)
                return false;
            if (message->GetName() == "driscord.cef.context") {
                context_ = message->GetArgumentList()->GetString(0).ToString();
                startVideo(frame, 1, 30);
                return true;
            }
            if (message->GetName() != "driscord.cef.video.frame")
                return false;
            const auto region = message->GetSharedMemoryRegion();
            if (!region || region->Size() < sizeof(activity_video::FrameHeader))
                return true;
            activity_video::FrameHeader header;
            std::memcpy(&header, region->Memory(), sizeof(header));
            const auto ack = CefProcessMessage::Create("driscord.cef.video.ack");
            ack->GetArgumentList()->SetString(0, std::to_string(header.context));
            ack->GetArgumentList()->SetString(1, std::to_string(header.stream));
            ack->GetArgumentList()->SetString(2, std::to_string(header.sequence));
            frame->SendProcessMessage(PID_RENDERER, ack);
            if (header.stream != std::uint64_t(stream_))
                return true;
            if (header.magic != activity_video::kMagic || header.version != activity_video::kVersion ||
                region->Size() != sizeof(header) + header.bytes) {
                fail();
                return true;
            }
            if (stream_ >= 5) {
                verifyVisual(browser, frame, header, region);
                return true;
            }
            if (header.bytes) {
                if (stream_ == 4) {
                    fail();
                    return true;
                }
                const int width = stream_ == 1 ? 64 : 32, height = stream_ == 1 ? 36 : 18;
                const auto* pixels = static_cast<const unsigned char*>(region->Memory()) + sizeof(header);
                if (header.width != unsigned(width) || header.height != unsigned(height) ||
                    header.bytes != unsigned(width * height * 4) || pixels[0] > 10 || pixels[1] > 10 ||
                    pixels[2] < 240 || pixels[3] < 240) {
                    qCritical() << "[cef-activities] invalid raw video pixels/size" << header.width << header.height;
                    fail();
                    return true;
                }
                if (!header.raw_track) {
                    qCritical() << "[cef-activities] raw track processor unavailable";
                    fail();
                    return true;
                }
                if (frames_++ == 0)
                    rateClock_.start();
#if defined(Q_OS_LINUX)
                if (frameWindow_ && !pixelsVerified_)
                    frameWindow_->update();
#endif
                if (!hidden_ && frameReady_
#if defined(Q_OS_LINUX)
                    && (!frameWindow_ || pixelsVerified_)
#endif
                ) {
                    // The first OSR paint must arrive before hiding; hiding
                    // on the first raw frame can suppress it indefinitely.
                    browser->GetHost()->WasHidden(true);
                    hidden_ = true;
                    startInput(browser);
                }
                if (!pausing_ && rateClock_.elapsed() >= 1000) {
                    const double fps = double(frames_ - 1) * 1000 / rateClock_.elapsed();
                    qInfo() << "[cef-activities] raw video verified" << width << height << "FPS" << fps;
                    const double minimum = stream_ == 1 ? 18 : stream_ == 2 ? 7 : 35;
                    const double maximum = stream_ == 1 ? 34 : stream_ == 2 ? 19 : 64;
                    if (fps < minimum || fps > maximum) {
                        fail();
                        return true;
                    }
                    if (stream_ == 1)
                        startVideo(frame, 2, 15);
                    else if (stream_ == 2)
                        startVideo(frame, 3, 0);
                    else {
                        pausing_ = true;
                        browser->GetMainFrame()->ExecuteJavaScript("document.querySelector('video').pause()",
                                                                   frame->GetURL(),
                                                                   0);
                    }
                }
            } else if (stream_ == 4) {
                // Input needs the original page. A hidden renderer can defer
                // its first paint until this resize; wait for those clicks
                // before moving its video into the presentation fixture.
                if (phase_ != Phase::Complete)
                    return true;
                if (header.viewport[0] == viewWidth_ && header.viewport[1] == viewHeight_ && header.rect[2] > 0 &&
                    header.rect[3] > 0 && !header.raw_track) {
                    qInfo() << "[cef-activities] hidden geometry-only resize verified";
                    if (!qEnvironmentVariableIsEmpty("DRISCORD_CEF_SMOKE_ASSETS")) {
                        if (!portalTesting_) {
                            portalTesting_ = true;
                            browser->GetHost()->WasHidden(false);
                            frame->ExecuteJavaScript("window.__smokePresentation()", frame->GetURL(), 0);
                        }
                    } else {
                        startStaticVisual(frame);
                    }
                }
            } else if (pausing_ && header.paused) {
                qInfo() << "[cef-activities] paused raw video heartbeat verified";
                viewWidth_ = 256;
                viewHeight_ = 144;
                browser->GetHost()->WasResized();
                startVideo(frame, 4, 15);
            }
            return true;
        }

    private:
        enum class VisualPhase
        {
            Canvas,
            Heartbeat,
            Changed,
            Clear,
            Image
        };

        enum class Phase
        {
            Loading,
            VideoClick,
            ControlClick,
            Complete
        };

        void startStaticVisual(CefRefPtr<CefFrame> frame) {
            visualPhase_ = VisualPhase::Canvas;
            frame->ExecuteJavaScript(
                "{const c=new "
                "OffscreenCanvas(512,512);c.getContext('2d').fillStyle='lime';c.getContext('2d').fillRect(0,0,512,512);"
                "const copy=VideoFrame.prototype.copyTo;VideoFrame.prototype.copyTo=function(...args){"
                "const result=copy.apply(this,args);VideoFrame.prototype.copyTo=copy;"
                "return result.then(()=>{c.width=0;setTimeout(()=>{c.width=512;"
                "c.getContext('2d').fillStyle='lime';c.getContext('2d').fillRect(0,0,512,512);"
                "window.dispatchEvent(new Event('driscord-activity-visual-change'));},50);});};"
                "window[Symbol.for('driscord.activity.visual-source')]={element:c,id:'canvas',token:'smoke',mediaId:'"
                "cover',revision:1};}",
                frame->GetURL(),
                0);
            startVideo(frame, 5, 15);
        }

        void verifyVisual(CefRefPtr<CefBrowser> browser,
                          CefRefPtr<CefFrame> frame,
                          const activity_video::FrameHeader& header,
                          CefRefPtr<CefSharedMemoryRegion> region) {
            Q_UNUSED(browser);
            if (visualPhase_ == VisualPhase::Clear) {
                if (header.bytes || header.has_source)
                    return;
                visualPhase_ = VisualPhase::Image;
                frame->ExecuteJavaScript(
                    "{const i=new Image();i.onload=()=>window.dispatchEvent(new "
                    "Event('driscord-activity-visual-change'));"
                    "window[Symbol.for('driscord.activity.visual-source')]={element:i,id:'image',token:'smoke',mediaId:"
                    "'cover2',revision:1};"
                    "i.src='data:image/svg+xml,%3Csvg xmlns=%22http://www.w3.org/2000/svg%22 width=%22300%22 "
                    "height=%22100%22%3E%3Cpath fill=%22lime%22 d=%22M0 0h300v100H0z%22/%3E%3C/svg%3E';}",
                    frame->GetURL(),
                    0);
                startVideo(frame, 6, 15);
                return;
            }
            if (!header.bytes) {
                if (visualPhase_ == VisualPhase::Heartbeat && header.has_source && header.paused && header.raw_track) {
                    visualPhase_ = VisualPhase::Changed;
                    frame->ExecuteJavaScript(
                        "{const v=window[Symbol.for('driscord.activity.visual-source')];"
                        "v.element.getContext('2d').fillStyle='blue';v.element.getContext('2d').fillRect(0,0,512,512);"
                        "++v.revision;window.dispatchEvent(new Event('driscord-activity-visual-change'));}",
                        frame->GetURL(),
                        0);
                }
                return;
            }
            const auto* pixel = static_cast<const unsigned char*>(region->Memory()) + sizeof(header);
            const bool blue = visualPhase_ == VisualPhase::Changed;
            const unsigned width = visualPhase_ == VisualPhase::Image ? 32 : 18;
            const unsigned height = visualPhase_ == VisualPhase::Image ? 10 : 18;
            if (header.width != width || header.height != height || header.bytes != width * height * 4 ||
                !header.has_source || !header.raw_track || !header.paused || header.rect[2] != 0 ||
                pixel[0] < (blue ? 240 : 0) || pixel[0] > (blue ? 255 : 10) || pixel[1] < (blue ? 0 : 240) ||
                pixel[1] > (blue ? 10 : 255) || pixel[2] > 10 || pixel[3] < 240 ||
                visualPhase_ == VisualPhase::Heartbeat) {
                qCritical() << "[cef-activities] invalid static visual pixels or unexpected redraw";
                fail();
                return;
            }
            if (visualPhase_ == VisualPhase::Canvas) {
                visualPhase_ = VisualPhase::Heartbeat;
                qInfo() << "[cef-activities] square offscreen canvas and unavailable-copy recovery verified";
            } else if (visualPhase_ == VisualPhase::Changed) {
                visualPhase_ = VisualPhase::Clear;
                frame->ExecuteJavaScript(
                    "{const v=window[Symbol.for('driscord.activity.visual-source')];v.element=null;++v.revision;"
                    "window.dispatchEvent(new Event('driscord-activity-visual-change'));}",
                    frame->GetURL(),
                    0);
            } else if (visualPhase_ == VisualPhase::Image) {
                qInfo() << "[cef-activities] static heartbeat, explicit clear and hidden image visual verified";
                rawReady_ = true;
                if (!qEnvironmentVariableIsEmpty("DRISCORD_CEF_SMOKE_VIDEO_DIR") && !qualityTesting_) {
                    qualityTesting_ = true;
                    browser->GetHost()->WasHidden(false);
                    frame->ExecuteJavaScript(
                        "window.__smokeQualitySwitch().then(()=>document.title='driscord-cef-quality-ready').catch(e=>"
                        "document.title='driscord-cef-quality-failed:'+e.message)",
                        frame->GetURL(),
                        0);
                } else {
                    finish();
                }
            }
        }

        void startVideo(CefRefPtr<CefFrame> frame, int stream, int fps) {
            stream_ = stream;
            frames_ = 0;
            const auto message = CefProcessMessage::Create("driscord.cef.video.start");
            auto values = message->GetArgumentList();
            values->SetString(0, context_);
            values->SetString(1, std::to_string(stream));
            values->SetString(2, "1");
            values->SetInt(3, stream == 1 ? 160 : 32);
            values->SetInt(4, stream == 1 ? 90 : 18);
            values->SetInt(5, fps);
            values->SetBool(6, true);
            values->SetBool(7, stream != 4);
            frame->SendProcessMessage(PID_RENDERER, message);
        }

        void fail() {
            if (auto completed = std::exchange(completed_, {}))
                completed(false);
        }

        void finish() {
            if (closing_ || !completed_ || phase_ != Phase::Complete || !rawReady_ ||
                (!qualityReady_ && !qEnvironmentVariableIsEmpty("DRISCORD_CEF_SMOKE_VIDEO_DIR")))
                return;
#if defined(Q_OS_LINUX)
            if (frameWindow_ && !pixelsVerified_)
                return;
#endif
            const auto reports = cefActivityMemoryReports();
#if defined(Q_OS_WIN)
            // Wine does not provide Chromium's process memory footprint counters.
            const bool allowUnavailable = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
#else
            const bool allowUnavailable = false;
#endif
            bool browser = false, renderer = false;
            for (const auto& report : reports) {
                const auto footprint = report.section(QStringLiteral("memory_footprint_bytes="), 1).section(' ', 0, 0);
                if (footprint.toLongLong() <= 0 && !(allowUnavailable && footprint == QStringLiteral("n/a")))
                    continue;
                browser = browser || report.contains(QStringLiteral("type=browser "));
                renderer = renderer || report.contains(QStringLiteral("type=renderer "));
            }
            if (!browser || !renderer) {
                // Memory sampling is asynchronous; bound the retry to the smoke browser UI lifetime.
                if (finishRetryTimer_ && !finishRetryTimer_->isActive())
                    finishRetryTimer_->start();
                return;
            }
            qInfo() << "[cef-activities] browser and renderer memory diagnostics verified" << reports;
            if (auto completed = std::exchange(completed_, {}))
                completed(true);
        }

        void startInput(CefRefPtr<CefBrowser> browser) {
            if (phase_ != Phase::Loading || !documentReady_ || !frameReady_ || !hidden_)
                return;
            phase_ = Phase::ControlClick;
            browser->GetHost()->SetFocus(true);
            click(browser, 80, 16);
        }

        void click(CefRefPtr<CefBrowser> browser, int x, int y) {
            CefMouseEvent event;
            event.x = x;
            event.y = y;
            browser->GetHost()->SendMouseMoveEvent(event, false);
            event.modifiers = EVENTFLAG_LEFT_MOUSE_BUTTON;
            browser->GetHost()->SendMouseClickEvent(event, MBT_LEFT, false, 1);
            event.modifiers = 0;
            browser->GetHost()->SendMouseClickEvent(event, MBT_LEFT, true, 1);
        }

        bool portalTesting_ = false;
        VisualPhase visualPhase_ = VisualPhase::Canvas;
        std::function<void(bool)> completed_;
        std::shared_ptr<QTcpServer> fixture_;
        CefRefPtr<CefBrowser> activeBrowser_;
        std::unique_ptr<QTimer> finishRetryTimer_;
#if defined(Q_OS_LINUX)
        std::unique_ptr<QTimer> gpuRetryTimer_;
        std::unique_ptr<QQuickWindow> frameWindow_;
        SmokeFrameItem* frameItem_ = nullptr;
        bool pixelsVerified_ = false;
        quint64 checkedRevision_ = 0;
        int gpuPaints_ = 0;
        int cpuPaints_ = 0;
#endif
        Phase phase_ = Phase::Loading;
        bool closing_ = false;
        bool documentReady_ = false;
        bool frameReady_ = false;
        std::string context_;
        int stream_ = 0;
        int frames_ = 0;
        bool pausing_ = false;
        bool rawReady_ = false;
        bool qualityTesting_ = false;
        bool qualityReady_ = false;
        bool hidden_ = false;
        int viewWidth_ = 128;
        int viewHeight_ = 96;
        QElapsedTimer rateClock_;
        IMPLEMENT_REFCOUNTING(SmokeBrowser);
    };
} // namespace

CefRefPtr<CefClient> createCefActivitySmokeBrowser(std::function<void(bool)> completed,
                                                   std::shared_ptr<QTcpServer> fixture) {
    return new SmokeBrowser(std::move(completed), std::move(fixture));
}

#if defined(DRISCORD_CEF_LIFECYCLE_TEST) && defined(Q_OS_LINUX)
namespace cef_lifecycle_test {
    void triggerSmokeGpuRetry(CefRefPtr<CefClient> client, CefRefPtr<CefBrowser> browser) {
        if (auto* smoke = dynamic_cast<SmokeBrowser*>(client.get()))
            smoke->scheduleGpuRetry(std::move(browser));
    }
    bool smokeGpuRetryActive(CefRefPtr<CefClient> client) {
        if (auto* smoke = dynamic_cast<SmokeBrowser*>(client.get()))
            return smoke->gpuRetryActive();
        return false;
    }
} // namespace cef_lifecycle_test
#endif

void startCefActivitySmokeTest(std::function<void(bool)> completed) {
    if (!cefActivitiesReady()) {
        ensureCefActivities(QCoreApplication::instance(),
                            [completed = std::move(completed)](const QString& error) mutable {
                                if (!error.isEmpty()) {
                                    qCritical() << "[cef-activities]" << error;
                                    completed(false);
                                    return;
                                }
                                startCefActivitySmokeTest(std::move(completed));
                            });
        return;
    }
    if (!beginCefActivityBrowserCreation()) {
        completed(false);
        return;
    }
    CefWindowInfo window;
    window.runtime_style = CEF_RUNTIME_STYLE_ALLOY;
    window.SetAsWindowless(0);
#if defined(Q_OS_LINUX)
    if (QQuickWindow::graphicsApi() == QSGRendererInterface::OpenGL &&
        !qEnvironmentVariableIsSet("DRISCORD_CEF_TEST_NO_GPU") &&
        !qEnvironmentVariableIsSet("DRISCORD_CEF_TEST_NO_GPU_FRAMES")) {
        const auto prepared = prepareCefActivityGpuFrames();
        window.shared_texture_enabled = prepared.has_value();
        if (!prepared)
            qInfo() << "[cef-activities] smoke software OSR fallback:" << prepared.error();
    }
#endif
    QFile videoFile(QStringLiteral(":/activities/smoke-video.webm"));
    if (!videoFile.open(QIODevice::ReadOnly)) {
        cancelCefActivityBrowserCreation();
        completed(false);
        return;
    }
    const auto video = videoFile.readAll();
    // Check real OSR DOM clicks after the first frame, including an overlapping control.
    const auto layout =
        QByteArrayLiteral("body{margin:0}#video{position:absolute;inset:0 32px 0 0;background:lime}"
                          "#raw{position:absolute;width:64px;height:36px;left:0;top:0}"
                          "#control{position:absolute;left:64px;top:0;width:32px;height:32px;border:0;padding:0;"
                          "background:red}");
    auto page = QByteArrayLiteral(
        "<link rel=stylesheet href='/layout.css'><video id=raw autoplay muted></video>"
        "<div id=video>Video</div><button id=control>Control</button><script>"
        "{const gl=document.createElement('canvas').getContext('webgl');"
        "const info=gl?.getExtension('WEBGL_debug_renderer_info');"
        "console.info('driscord-cef-gpu:'+ (info?gl.getParameter(info.UNMASKED_RENDERER_WEBGL):'unavailable'));}"
        "document.getElementById('video').onclick=()=>document.title='driscord-cef-video-click';"
        "document.getElementById('control').onclick=()=>document.title='driscord-cef-control-click';"
        "const video=document.querySelector('video');video.loop=true;"
        "video.onloadeddata=()=>{document.title='driscord-cef-ready';video.play().catch(()=>document.title='driscord-"
        "cef-error');};"
        "video.onerror=()=>document.title='driscord-cef-error';video.src='/video.webm';</script>");
    QByteArray sdk, css;
    const auto assetRoot = qEnvironmentVariable("DRISCORD_CEF_SMOKE_ASSETS");
    if (!assetRoot.isEmpty()) {
        QFile sdkFile(QDir(assetRoot).filePath(QStringLiteral("sdk.js")));
        QFile cssFile(QDir(assetRoot).filePath(QStringLiteral("presentation.css")));
        if (!sdkFile.open(QIODevice::ReadOnly) || !cssFile.open(QIODevice::ReadOnly) || sdkFile.size() > 256 * 1024 ||
            cssFile.size() > 64 * 1024) {
            cancelCefActivityBrowserCreation();
            completed(false);
            return;
        }
        sdk = sdkFile.readAll();
        css = cssFile.readAll();
        page += QByteArrayLiteral(R"JS(<script type="module">
            import {createActivityClient} from '/sdk.js';
            const video=document.getElementById('raw'), parent=video.parentNode;
            // Music reserves a scrollbar gutter inline; the shared portal must reclaim it.
            document.documentElement.style.scrollbarGutter='stable';
            let clock=0,phase='video';
            const post=message=>window.postMessage({source:'driscord-activity-host',...message},location.origin);
            const mode=(presentation,presentationId)=>post({type:'media-demand',video:true,presentation,presentationId,width:256,height:144,fps:30});
            window.addEventListener('message',event=>{
                const m=event.data;
                if(m?.source!=='driscord-activity-app')return;
                if(m.type==='getContext')post({type:'context',context:{capabilities:{localPresentation:true,localVisualPresentation:true,localVideoSource:true,cefPresentation:true,pictureInPictureLayouts:true},
                    mediaDemand:{video:true,presentation:'inline',presentationId:'smoke-inline',width:256,height:144,fps:30}}});
                const p=m.payload;
                if(m.type!=='publishVideo'||p.clear)return;
                if(phase==='video'&&p.surfaceId==='smoke-pip'&&p.surfaceMode==='picture-in-picture'){
                    const valid=document.body.hasAttribute('data-driscord-pip')&&video.parentNode.hasAttribute('data-driscord-visual-stage')&&
                        video===document.getElementById('raw')&&!video.paused&&video.currentTime>=clock&&video.getBoundingClientRect().width===innerWidth&&
                        document.documentElement.clientWidth===innerWidth;
                    if(!valid){document.title='driscord-cef-portal-failed';return;}
                    phase='cef';
                    const before=window[Symbol.for('driscord.activity.visual-source')];
                    presentation.clear();
                    presentation=activity.registerPresentation({actions:{}});
                    presentation.update({mediaId:'replacement',title:'Replacement'});
                    presentation.clear();
                    const after=window[Symbol.for('driscord.activity.visual-source')];
                    if(after?.element!==video||after.id!==before.id||video.parentNode===parent){
                        document.title='driscord-cef-portal-failed';return;
                    }
                    presentation.update({mediaId:'custom',layout:'cef'});
                    requestAnimationFrame(()=>requestAnimationFrame(()=>{
                        const valid=video.parentNode===parent&&!document.body.hasAttribute('data-driscord-pip')&&
                            !video.paused&&video.currentTime>=clock;
                        if(!valid){document.title='driscord-cef-portal-failed';return;}
                        phase='audio';
                        presentation.update({mediaId:'audio',layout:'audio',title:'Track',artist:'Artist',backgroundColor:'#442b43'});
                    }));
                }
                else if(phase==='audio'&&p.surfaceId==='smoke-pip'&&p.surfaceMode==='picture-in-picture'){
                    const stage=video.parentNode,style=getComputedStyle(stage);
                    const valid=document.body.hasAttribute('data-driscord-pip')&&video.parentNode.hasAttribute('data-driscord-visual-stage')&&
                        !video.paused&&video.currentTime>=clock&&document.documentElement.clientWidth===innerWidth&&
                        stage.getBoundingClientRect().width===innerWidth&&getComputedStyle(video).borderTopLeftRadius==='8px'&&
                        style.backgroundColor==='rgb(68, 43, 67)';
                    if(!valid){document.title='driscord-cef-portal-failed';return;}
                    phase='returning';mode('inline','smoke-return');
                }
                if(p.surfaceId==='smoke-return'&&p.surfaceMode==='inline'){
                    const valid=video.parentNode===parent&&!video.paused&&video.currentTime>=clock&&!document.body.hasAttribute('data-driscord-pip');
                    output.clear();
                    document.title=valid?'driscord-cef-portal-restored':'driscord-cef-portal-failed';
                }
            });
            const activity=createActivityClient(),output=activity.registerVideo();
            let presentation=activity.registerPresentation({actions:{}});
            output.setSource(video,{key:'smoke'});presentation.update({mediaId:'smoke'});
            window.__smokePresentation=()=>{clock=video.currentTime;video.play().then(()=>mode('picture-in-picture','smoke-pip'));};
        </script>)JS");
    }
    QMap<QByteArray, QByteArray> handoffAssets;
    const auto videoRoot = qEnvironmentVariable("DRISCORD_CEF_SMOKE_VIDEO_DIR");
    if (!videoRoot.isEmpty()) {
        for (const auto& name : {"shaka.js",
                                 "quality_switch.mjs",
                                 "media_player.mjs",
                                 "quality.mjs",
                                 "i18n.mjs",
                                 "locales/en.json",
                                 "locales/ru.json",
                                 "handoff.mjs",
                                 "ladder.mpd",
                                 "audio.mpd",
                                 "high.webm",
                                 "low.webm",
                                 "audio.webm"}) {
            QFile file(QDir(videoRoot).filePath(QString::fromUtf8(name)));
            if (!file.open(QIODevice::ReadOnly) || file.size() > 8 * 1024 * 1024) {
                cancelCefActivityBrowserCreation();
                completed(false);
                return;
            }
            const QByteArray key = QByteArray(name) == "audio.webm" ? QByteArray("/media/stream/fixture/audio")
                                   : QByteArray(name).endsWith(".webm")
                                       ? QByteArray("/media/stream/fixture/video-") + QByteArray(name).chopped(5)
                                       : QByteArray("/") + name;
            handoffAssets.insert(key, file.readAll());
        }
        handoffAssets.insert("/media/file/fixture/audio", handoffAssets.value("/audio.mpd"));
        handoffAssets.insert("/media/file/fixture/video/adaptive", handoffAssets.value("/ladder.mpd"));
        page += QByteArrayLiteral("<script>window.__smokeQualitySwitch=async()=>{await new Promise((resolve,reject)=>{"
                                  "const s=document.createElement('script');s.src='/shaka.js';s.onload=resolve;"
                                  "s.onerror=()=>reject(new Error('Shaka fixture load'));document.head.append(s);});"
                                  "return(await import('/handoff.mjs')).run();};</script>");
    }
    auto fixture = std::make_shared<QTcpServer>();
    if (!fixture->listen(QHostAddress::LocalHost, 0)) {
        cancelCefActivityBrowserCreation();
        completed(false);
        return;
    }
    QObject::connect(
        fixture.get(),
        &QTcpServer::newConnection,
        fixture.get(),
        [server = fixture.get(), page, video, sdk, css, layout, handoffAssets] {
            while (auto* socket = server->nextPendingConnection()) {
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(
                    socket,
                    &QTcpSocket::readyRead,
                    socket,
                    [socket, page, video, sdk, css, layout, handoffAssets] {
                        const auto request = socket->readAll();
                        const auto path = request.split(' ').value(1);
                        if (path == "/raw-video")
                            qInfo() << "[cef-activities] smoke page requested";
                        const auto asset = handoffAssets.constFind(path);
                        const bool media = request.startsWith("GET /video.webm ") || path.startsWith("/media/stream/");
                        const bool script =
                            request.startsWith("GET /sdk.js ") || path.endsWith(".js") || path.endsWith(".mjs");
                        const bool manifest = path.endsWith(".mpd") || path.startsWith("/media/file/");
                        const bool sheet = request.startsWith("GET /gateway/activities/presentation.css ") ||
                                           request.startsWith("GET /layout.css ");
                        const auto& body = asset != handoffAssets.cend() ? asset.value()
                                           : media                       ? video
                                           : script                      ? sdk
                                           : sheet ? request.startsWith("GET /layout.css ") ? layout : css
                                                   : page;
                        qsizetype begin = 0, end = body.size() - 1;
                        bool partial = false;
                        if (media)
                            for (const auto& line : request.split('\n')) {
                                if (!line.trimmed().toLower().startsWith("range: bytes="))
                                    continue;
                                const auto range = line.trimmed().sliced(13).split('-');
                                if (range.size() != 2)
                                    continue;
                                bool valid = false;
                                const auto first = range[0].toLongLong(&valid);
                                if (!valid || first < 0 || first >= body.size())
                                    continue;
                                const auto last = range[1].isEmpty() ? body.size() - 1 : range[1].toLongLong();
                                if (last < first || last >= body.size())
                                    continue;
                                begin = first;
                                end = last;
                                partial = true;
                            }
                        QByteArray response = partial ? "HTTP/1.1 206 Partial Content\r\n" : "HTTP/1.1 200 OK\r\n";
                        response += media    ? (path == "/media/stream/fixture/audio"
                                                    ? "Content-Type: audio/webm\r\nAccept-Ranges: bytes\r\n"
                                                    : "Content-Type: video/webm\r\nAccept-Ranges: bytes\r\n")
                                    : script ? "Content-Type: text/javascript\r\n"
                                    : path.endsWith(".json") ? "Content-Type: application/json\r\n"
                                    : manifest               ? "Content-Type: application/dash+xml\r\n"
                                    : sheet ? "Content-Type: text/css\r\n"
                                            : "Content-Type: text/html\r\nContent-Security-Policy: default-src 'self'; "
                                              "script-src 'self' 'unsafe-inline'; style-src 'self'; img-src 'self' "
                                              "data:; media-src 'self' blob:\r\n";
                        if (partial)
                            response += "Content-Range: bytes " + QByteArray::number(begin) + '-' +
                                        QByteArray::number(end) + '/' + QByteArray::number(body.size()) + "\r\n";
                        response +=
                            "Content-Length: " + QByteArray::number(end - begin + 1) + "\r\nConnection: close\r\n\r\n";
                        socket->write(response + body.sliced(begin, end - begin + 1));
                        socket->disconnectFromHost();
                    });
            }
        });
    const auto url = QStringLiteral("http://127.0.0.1:%1/raw-video").arg(fixture->serverPort()).toStdString();
    auto info = CefDictionaryValue::Create();
    info->SetString("activity_url", url);
    info->SetString("activity_relay", "(function(){return function(){};})()");
    CefBrowserSettings settings;
    settings.windowless_frame_rate = 60;
    qInfo() << "[cef-activities] smoke creating browser";
    // Use an isolated, in-memory request context just like CefActivityBrowser.
    const auto context = CefRequestContext::CreateContext(CefRequestContextSettings{}, nullptr);
    if (!context || !CefBrowserHost::CreateBrowser(window,
                                                   createCefActivitySmokeBrowser(completed, fixture),
                                                   url,
                                                   settings,
                                                   info,
                                                   context)) {
        cancelCefActivityBrowserCreation();
        completed(false);
    }
}
#else
void startCefActivitySmokeTest(std::function<void(bool)> completed) { completed(false); }
#endif
