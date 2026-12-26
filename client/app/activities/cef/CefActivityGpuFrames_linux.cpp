#include "activities/cef/CefActivityGpuFrames.h"
#include "activities/cef/CefActivityGpuPool.h"

#include "include/internal/cef_types.h"

#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QPointer>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSGTexture>
#include <QThread>

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

namespace {
    constexpr quint32 drmArgb8888 = 0x34325241;
    constexpr quint32 drmAbgr8888 = 0x34324241;
    constexpr quint64 invalidModifier = 0x00ffffffffffffff;
    using ImageTarget = void (*)(GLenum, void*);

    QString eglFailure(const char* operation) {
        return QStringLiteral("%1 failed (EGL 0x%2)")
            .arg(QString::fromLatin1(operation), QString::number(static_cast<quint32>(eglGetError()), 16));
    }

    class CurrentContext final {
    public:
        CurrentContext(QOpenGLContext* context, QOffscreenSurface* surface);
        ~CurrentContext();
        bool valid() const;

    private:
        QOpenGLContext* m_context;
        QPointer<QOpenGLContext> m_previous;
        QSurface* m_previousSurface;
        bool m_changed;
        bool m_valid;
    };

    CurrentContext::CurrentContext(QOpenGLContext* context, QOffscreenSurface* surface)
        : m_context(context)
        , m_previous(QOpenGLContext::currentContext())
        , m_previousSurface(m_previous ? m_previous->surface() : nullptr)
        , m_changed(m_previous != context || m_previousSurface != surface)
        , m_valid(!m_changed || context->makeCurrent(surface)) {}

    CurrentContext::~CurrentContext() {
        if (!m_valid || !m_changed)
            return;
        m_context->doneCurrent();
        if (m_previous && m_previousSurface)
            m_previous->makeCurrent(m_previousSurface);
    }
    bool CurrentContext::valid() const { return m_valid; }

    class ProducerContext final : public QObject {
    public:
        ProducerContext();
        ~ProducerContext() override;
        std::expected<void, QString> initialize();
        std::expected<GLuint, QString> compile(GLenum type, const QByteArray& source);
        std::expected<void, QString> checkModifier(quint32 format, quint64 modifier);
        void deleteTexture(GLuint texture, const std::vector<GLsync>& fences);
        QOpenGLContext* context = nullptr;
        QOffscreenSurface* surface = nullptr;
        EGLDisplay display = EGL_NO_DISPLAY;
        PFNEGLCREATEIMAGEKHRPROC createImage = nullptr;
        PFNEGLDESTROYIMAGEKHRPROC destroyImage = nullptr;
        PFNEGLQUERYDMABUFMODIFIERSEXTPROC queryModifiers = nullptr;
        ImageTarget imageTarget = nullptr;
        bool modifiers = false;
        bool nvidiaVendor = false;
        struct CachedModifiers {
            std::vector<EGLuint64KHR> values;
            std::vector<EGLBoolean> externalOnly;
        };
        std::map<std::pair<EGLDisplay, quint32>, CachedModifiers> modifierCache;
        GLuint program = 0;
        GLuint vertexArray = 0;
        GLuint framebuffer = 0;
        GLint originLocation = -1;
    };

    ProducerContext::ProducerContext()
        : QObject(QCoreApplication::instance()) {}

    ProducerContext::~ProducerContext() {
        if (!context || !surface || !context->isValid() || !surface->isValid())
            return;
        CurrentContext current(context, surface);
        if (!current.valid())
            return;
        auto* functions = context->extraFunctions();
        if (program)
            functions->glDeleteProgram(program);
        if (vertexArray)
            functions->glDeleteVertexArrays(1, &vertexArray);
        if (framebuffer)
            functions->glDeleteFramebuffers(1, &framebuffer);
    }

    std::expected<GLuint, QString> ProducerContext::compile(GLenum type, const QByteArray& source) {
        auto* functions = context->extraFunctions();
        const auto shader = functions->glCreateShader(type);
        const auto* text = source.constData();
        functions->glShaderSource(shader, 1, &text, nullptr);
        functions->glCompileShader(shader);
        GLint compiled = GL_FALSE;
        functions->glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
        if (compiled == GL_TRUE)
            return shader;
        GLint length = 0;
        functions->glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
        QByteArray log(std::max(length, 1), '\0');
        functions->glGetShaderInfoLog(shader, static_cast<GLsizei>(log.size()), nullptr, log.data());
        functions->glDeleteShader(shader);
        return std::unexpected(QStringLiteral("Compile the CEF DMA-BUF GPU shader: %1").arg(QString::fromUtf8(log)));
    }

    std::expected<void, QString> ProducerContext::initialize() {
        auto* share = QOpenGLContext::globalShareContext();
        if (!share || !share->isValid())
            return std::unexpected(QStringLiteral("CEF GPU composition requires the Qt global OpenGL share context"));
        context = new QOpenGLContext(this);
        context->setFormat(share->format());
        context->setShareContext(share);
        context->setScreen(share->screen());
        if (!context->create() || !QOpenGLContext::areSharing(context, share))
            return std::unexpected(QStringLiteral("Create the shared CEF OpenGL GPU context"));
        surface = new QOffscreenSurface(share->screen(), this);
        surface->setFormat(context->format());
        surface->create();
        if (!surface->isValid())
            return std::unexpected(QStringLiteral("Create the CEF offscreen GPU surface"));
        CurrentContext current(context, surface);
        if (!current.valid())
            return std::unexpected(QStringLiteral("Activate the CEF offscreen GPU context"));
#if QT_CONFIG(egl)
        auto* native = context->nativeInterface<QNativeInterface::QEGLContext>();
        if (!native)
            return std::unexpected(QStringLiteral("CEF DMA-BUF composition requires Qt EGL, including xcb_egl on X11"));
        display = native->display();
#else
        return std::unexpected(QStringLiteral("The Qt build has no public EGL context interface"));
#endif
        const auto* extensionText = eglQueryString(display, EGL_EXTENSIONS);
        const auto extensions = QByteArray(extensionText ? extensionText : "").split(' ');
        if (!extensions.contains(QByteArrayLiteral("EGL_EXT_image_dma_buf_import")))
            return std::unexpected(QStringLiteral("The Qt EGL display cannot import DMA-BUF GPU images"));
        modifiers = extensions.contains(QByteArrayLiteral("EGL_EXT_image_dma_buf_import_modifiers"));
        createImage = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(context->getProcAddress("eglCreateImageKHR"));
        destroyImage = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(context->getProcAddress("eglDestroyImageKHR"));
        queryModifiers =
            reinterpret_cast<PFNEGLQUERYDMABUFMODIFIERSEXTPROC>(context->getProcAddress("eglQueryDmaBufModifiersEXT"));
        imageTarget = reinterpret_cast<ImageTarget>(context->getProcAddress("glEGLImageTargetTexture2DOES"));
        if (!createImage || !destroyImage || !imageTarget)
            return std::unexpected(QStringLiteral("The Qt EGL display lacks the DMA-BUF OpenGL import functions"));
        auto* functions = context->extraFunctions();
        functions->initializeOpenGLFunctions();
        const auto* vendorText = reinterpret_cast<const char*>(functions->glGetString(GL_VENDOR));
        nvidiaVendor = vendorText != nullptr &&
                       QString::fromLatin1(vendorText).contains(QLatin1StringView("nvidia"), Qt::CaseInsensitive);
        const auto prefix = context->isOpenGLES() ? QByteArrayLiteral("#version 300 es\nprecision highp float;\n")
                                                  : QByteArrayLiteral("#version 150\n");
        auto vertex = compile(GL_VERTEX_SHADER, prefix + R"(
void main() {
    vec2 corner = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
}
)");
        if (!vertex)
            return std::unexpected(vertex.error());
        auto fragment = compile(GL_FRAGMENT_SHADER, prefix + R"(
uniform sampler2D sourceTexture;
uniform ivec2 sourceOrigin;
out vec4 color;
void main() {
    color = texelFetch(sourceTexture, ivec2(gl_FragCoord.xy) + sourceOrigin, 0);
}
)");
        if (!fragment) {
            functions->glDeleteShader(*vertex);
            return std::unexpected(fragment.error());
        }
        program = functions->glCreateProgram();
        functions->glAttachShader(program, *vertex);
        functions->glAttachShader(program, *fragment);
        functions->glLinkProgram(program);
        functions->glDeleteShader(*vertex);
        functions->glDeleteShader(*fragment);
        GLint linked = GL_FALSE;
        functions->glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (linked != GL_TRUE)
            return std::unexpected(QStringLiteral("Link the CEF DMA-BUF GPU conversion program"));
        functions->glUseProgram(program);
        functions->glUniform1i(functions->glGetUniformLocation(program, "sourceTexture"), 0);
        originLocation = functions->glGetUniformLocation(program, "sourceOrigin");
        functions->glGenVertexArrays(1, &vertexArray);
        functions->glGenFramebuffers(1, &framebuffer);
        return {};
    }

    std::expected<void, QString> ProducerContext::checkModifier(quint32 format, quint64 modifier) {
        if (modifier == invalidModifier)
            return {};
        if (!modifiers) {
            if (modifier == 0)
                return {};
            return std::unexpected(QStringLiteral("The Qt EGL display cannot import explicit DMA-BUF modifiers"));
        }
        if (!queryModifiers)
            return std::unexpected(QStringLiteral("The Qt EGL display cannot query DMA-BUF GPU modifiers"));
        const auto cacheKey = std::pair{display, format};
        auto entry = modifierCache.find(cacheKey);
        if (entry == modifierCache.end()) {
            EGLint count = 0;
            if (!queryModifiers(display, static_cast<EGLint>(format), 0, nullptr, nullptr, &count) || count <= 0)
                return std::unexpected(eglFailure("Query DMA-BUF modifiers for the CEF pixel format"));
            CachedModifiers cached;
            cached.values.resize(static_cast<size_t>(count));
            cached.externalOnly.resize(static_cast<size_t>(count));
            if (!queryModifiers(display,
                                static_cast<EGLint>(format),
                                count,
                                cached.values.data(),
                                cached.externalOnly.data(),
                                &count))
                return std::unexpected(eglFailure("Read DMA-BUF modifiers for the CEF pixel format"));
            cached.values.resize(static_cast<size_t>(count));
            cached.externalOnly.resize(static_cast<size_t>(count));
            entry = modifierCache.emplace(cacheKey, std::move(cached)).first;
        }
        const auto& cached = entry->second;
        for (size_t index = 0; index < cached.values.size(); ++index) {
            if (cached.values[index] == modifier) {
                if (cached.externalOnly[index])
                    return std::unexpected(
                        QStringLiteral("The CEF DMA-BUF modifier only supports external GL textures"));
                return {};
            }
        }
        return std::unexpected(QStringLiteral("The Qt EGL display does not support the CEF DMA-BUF modifier"));
    }

    void ProducerContext::deleteTexture(GLuint texture, const std::vector<GLsync>& fences) {
        CurrentContext current(context, surface);
        if (current.valid()) {
            for (auto fence : fences) context->extraFunctions()->glDeleteSync(fence);
            context->extraFunctions()->glDeleteTextures(1, &texture);
        }
    }

    struct ProducerOwner final : std::enable_shared_from_this<ProducerOwner> {
        ~ProducerOwner();
        void releaseTexture(GLuint texture, std::vector<GLsync> fences);
        QPointer<ProducerContext> producer;
    };

    ProducerOwner::~ProducerOwner() {
        if (!producer)
            return;
        if (QThread::currentThread() == producer->thread())
            delete producer.data();
        else
            producer->deleteLater();
    }

    void ProducerOwner::releaseTexture(GLuint texture, std::vector<GLsync> fences) {
        if (!producer)
            return;
        auto* current = QOpenGLContext::currentContext();
        if (current && QOpenGLContext::areSharing(current, producer->context)) {
            for (auto fence : fences) current->extraFunctions()->glDeleteSync(fence);
            current->extraFunctions()->glDeleteTextures(1, &texture);
        } else if (QThread::currentThread() == producer->thread()) {
            producer->deleteTexture(texture, fences);
        } else {
            auto retained = shared_from_this();
            QMetaObject::invokeMethod(
                producer,
                [retained, texture, fences = std::move(fences)] {
                    if (retained->producer)
                        retained->producer->deleteTexture(texture, fences);
                },
                Qt::QueuedConnection);
        }
    }

    struct GlStorage {
        ~GlStorage();
        bool ready();
        std::shared_ptr<ProducerOwner> owner;
        GLuint texture = 0;
        QSize size;
        std::mutex mutex;
        GLsync writeFence = nullptr;
        std::vector<GLsync> fences;
        bool reusable = true;
    };

    GlStorage::~GlStorage() {
        if (writeFence)
            fences.push_back(std::exchange(writeFence, nullptr));
        if (texture && owner)
            owner->releaseTexture(texture, std::move(fences));
    }

    bool GlStorage::ready() {
        std::scoped_lock lock(mutex);
        if (!reusable)
            return true;
        auto* functions = QOpenGLContext::currentContext()->extraFunctions();
        if (writeFence) {
            const auto status = functions->glClientWaitSync(writeFence, 0, 0);
            if (status == GL_TIMEOUT_EXPIRED)
                return false;
            if (status == GL_WAIT_FAILED)
                reusable = false;
            functions->glDeleteSync(writeFence);
            writeFence = nullptr;
        }
        std::erase_if(fences, [&](GLsync fence) {
            const auto status = functions->glClientWaitSync(fence, 0, 0);
            if (status == GL_TIMEOUT_EXPIRED)
                return false;
            if (status == GL_WAIT_FAILED)
                reusable = false;
            functions->glDeleteSync(fence);
            return true;
        });
        return !reusable || fences.empty();
    }

    struct ImportedImage {
        ~ImportedImage();
        ProducerContext* producer;
        EGLImageKHR image = EGL_NO_IMAGE_KHR;
        GLuint texture = 0;
    };

    ImportedImage::~ImportedImage() {
        if (texture)
            producer->context->extraFunctions()->glDeleteTextures(1, &texture);
        if (image != EGL_NO_IMAGE_KHR)
            producer->destroyImage(producer->display, image);
    }
} // namespace

struct CefActivityGpuFrame::Impl {
    std::shared_ptr<GlStorage> storage;
    QSize size;
};

struct CefActivityGpuTexture::Impl {
    ~Impl();
    std::shared_ptr<GlStorage> storage;
    std::unique_ptr<QSGTexture> texture;
};

struct CefActivityGpuFrames::Impl {
    std::shared_ptr<ProducerOwner> owner;
    CefActivityGpuPool<GlStorage> pool;
};

CefActivityGpuTexture::Impl::~Impl() {
    texture.reset();
    if (!storage)
        return;
    std::scoped_lock lock(storage->mutex);
    if (!storage->reusable)
        return;
    auto* current = QOpenGLContext::currentContext();
    const auto& producer = storage->owner->producer;
    if (!current || !producer || !QOpenGLContext::areSharing(current, producer->context)) {
        storage->reusable = false;
        return;
    }
    auto* functions = current->extraFunctions();
    std::erase_if(storage->fences, [&](GLsync fence) {
        const auto status = functions->glClientWaitSync(fence, 0, 0);
        if (status == GL_TIMEOUT_EXPIRED)
            return false;
        if (status == GL_WAIT_FAILED)
            storage->reusable = false;
        functions->glDeleteSync(fence);
        return true;
    });
    if (!storage->reusable || storage->fences.size() >= CefActivityGpuPool<GlStorage>::capacity) {
        storage->reusable = false;
        return;
    }
    const auto fence = functions->glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (fence)
        storage->fences.push_back(fence);
    else
        storage->reusable = false;
    functions->glFlush();
}

CefActivityGpuFrames::CefActivityGpuFrames()
    : m_impl(std::make_unique<Impl>()) {}
CefActivityGpuFrames::~CefActivityGpuFrames() = default;
std::expected<void, QString> CefActivityGpuFrames::initialize() {
    if (!QCoreApplication::instance() || QThread::currentThread() != QCoreApplication::instance()->thread())
        return std::unexpected(QStringLiteral("CEF DMA-BUF GPU setup must run on the application thread"));
    if (!m_impl->owner) {
        auto owner = std::make_shared<ProducerOwner>();
        owner->producer = new ProducerContext;
        auto initialized = owner->producer->initialize();
        if (!initialized)
            return std::unexpected(initialized.error());
        m_impl->owner = std::move(owner);
    }
    return {};
}
bool CefActivityGpuFrames::trim() {
    if (!m_impl->owner || !m_impl->owner->producer)
        return false;
    const auto& producer = m_impl->owner->producer;
    CurrentContext current(producer->context, producer->surface);
    return current.valid() && m_impl->pool.trim(0);
}

std::expected<std::shared_ptr<const CefActivityGpuFrame>, QString>
CefActivityGpuFrames::copy(void* sharedHandle, const QRect& visibleRect, std::size_t maxFrames) {
    if (!sharedHandle)
        return std::unexpected(QStringLiteral("CEF supplied no DMA-BUF GPU frame description"));
    if (!QCoreApplication::instance() || QThread::currentThread() != QCoreApplication::instance()->thread())
        return std::unexpected(QStringLiteral("CEF DMA-BUF GPU copies must run on the application thread"));
    const auto& source = *static_cast<const cef_accelerated_paint_info_t*>(sharedHandle);
    if (source.plane_count < 1 || source.plane_count > kAcceleratedPaintMaxPlanes)
        return std::unexpected(QStringLiteral("CEF supplied an invalid DMA-BUF plane count"));
    const QSize codedSize(source.extra.coded_size.width, source.extra.coded_size.height);
    if (codedSize.isEmpty() || visibleRect.isEmpty() || !QRect(QPoint(), codedSize).contains(visibleRect))
        return std::unexpected(QStringLiteral("CEF supplied an invalid DMA-BUF visible rectangle"));
    quint32 format = 0;
    switch (source.format) {
        case CEF_COLOR_TYPE_RGBA_8888:
            format = drmAbgr8888;
            break;
        case CEF_COLOR_TYPE_BGRA_8888:
            format = drmArgb8888;
            break;
        default:
            return std::unexpected(QStringLiteral("CEF supplied an unsupported DMA-BUF pixel format"));
    }
    auto initialized = initialize();
    if (!initialized)
        return std::unexpected(initialized.error());
    auto* producer = m_impl->owner->producer.data();
    if (!producer)
        return std::unexpected(QStringLiteral("The CEF GPU producer context has been destroyed"));
    CurrentContext current(producer->context, producer->surface);
    if (!current.valid())
        return std::unexpected(QStringLiteral("Activate the shared CEF DMA-BUF GPU context"));
    auto supported = producer->checkModifier(format, source.modifier);
    if (!supported)
        return std::unexpected(supported.error());
    auto* slot = m_impl->pool.available(visibleRect.size(), maxFrames);
    if (!slot)
        return std::shared_ptr<const CefActivityGpuFrame>{};

    constexpr std::array<EGLint, 4> fdKeys{EGL_DMA_BUF_PLANE0_FD_EXT,
                                           EGL_DMA_BUF_PLANE1_FD_EXT,
                                           EGL_DMA_BUF_PLANE2_FD_EXT,
                                           EGL_DMA_BUF_PLANE3_FD_EXT};
    constexpr std::array<EGLint, 4> offsetKeys{EGL_DMA_BUF_PLANE0_OFFSET_EXT,
                                               EGL_DMA_BUF_PLANE1_OFFSET_EXT,
                                               EGL_DMA_BUF_PLANE2_OFFSET_EXT,
                                               EGL_DMA_BUF_PLANE3_OFFSET_EXT};
    constexpr std::array<EGLint, 4> strideKeys{EGL_DMA_BUF_PLANE0_PITCH_EXT,
                                               EGL_DMA_BUF_PLANE1_PITCH_EXT,
                                               EGL_DMA_BUF_PLANE2_PITCH_EXT,
                                               EGL_DMA_BUF_PLANE3_PITCH_EXT};
    constexpr std::array<EGLint, 4> modifierLowKeys{EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT,
                                                    EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT,
                                                    EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT,
                                                    EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT};
    constexpr std::array<EGLint, 4> modifierHighKeys{EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT,
                                                     EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT,
                                                     EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT,
                                                     EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT};
    std::vector<EGLint> attributes{EGL_WIDTH,
                                   codedSize.width(),
                                   EGL_HEIGHT,
                                   codedSize.height(),
                                   EGL_LINUX_DRM_FOURCC_EXT,
                                   static_cast<EGLint>(format)};
    for (int index = 0; index < source.plane_count; ++index) {
        const auto& plane = source.planes[index];
        if (plane.fd < 0 || plane.stride == 0 ||
            plane.stride > static_cast<quint32>(std::numeric_limits<EGLint>::max()) ||
            plane.offset > static_cast<quint64>(std::numeric_limits<EGLint>::max()))
            return std::unexpected(QStringLiteral("CEF supplied an invalid DMA-BUF plane descriptor"));
        attributes.insert(attributes.end(),
                          {fdKeys[index],
                           plane.fd,
                           offsetKeys[index],
                           static_cast<EGLint>(plane.offset),
                           strideKeys[index],
                           static_cast<EGLint>(plane.stride)});
        if (producer->modifiers && source.modifier != invalidModifier) {
            attributes.insert(attributes.end(),
                              {modifierLowKeys[index],
                               static_cast<EGLint>(source.modifier & 0xffffffff),
                               modifierHighKeys[index],
                               static_cast<EGLint>(source.modifier >> 32)});
        }
    }
    attributes.push_back(EGL_NONE);
    ImportedImage imported{producer};
    // The pinned CEF SDK waits for the producer GPU work before this callback;
    // a consumer cannot reconstruct a missing producer fence on NVIDIA.
    imported.image =
        producer->createImage(producer->display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attributes.data());
    if (imported.image == EGL_NO_IMAGE_KHR)
        return std::unexpected(eglFailure("Import the CEF DMA-BUF GPU image"));
    auto* functions = producer->context->extraFunctions();
    const auto previousError = functions->glGetError();
    if (previousError != GL_NO_ERROR)
        return std::unexpected(QStringLiteral("The CEF OpenGL producer has an existing GPU error (0x%1)")
                                   .arg(QString::number(previousError, 16)));
    functions->glActiveTexture(GL_TEXTURE0);
    functions->glGenTextures(1, &imported.texture);
    functions->glBindTexture(GL_TEXTURE_2D, imported.texture);
    producer->imageTarget(GL_TEXTURE_2D, imported.image);
    functions->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    functions->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    functions->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    functions->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    const auto importError = functions->glGetError();
    if (importError != GL_NO_ERROR)
        return std::unexpected(
            QStringLiteral("Bind the CEF DMA-BUF GPU texture failed (GL 0x%1)").arg(QString::number(importError, 16)));

    auto frame = std::make_unique<CefActivityGpuFrame::Impl>();
    frame->size = visibleRect.size();
    if (!*slot || !(*slot)->reusable || (*slot)->size != frame->size) {
        auto storage = std::make_shared<GlStorage>();
        storage->owner = m_impl->owner;
        storage->size = frame->size;
        functions->glGenTextures(1, &storage->texture);
        functions->glBindTexture(GL_TEXTURE_2D, storage->texture);
        functions->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        functions->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        functions->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        functions->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        functions->glTexImage2D(GL_TEXTURE_2D,
                                0,
                                GL_RGBA8,
                                frame->size.width(),
                                frame->size.height(),
                                0,
                                GL_RGBA,
                                GL_UNSIGNED_BYTE,
                                nullptr);
        if (!storage->texture || functions->glGetError() != GL_NO_ERROR)
            return std::unexpected(QStringLiteral("Allocate the owned CEF RGBA GPU render target"));
        *slot = std::move(storage);
    }
    frame->storage = *slot;
    functions->glBindFramebuffer(GL_FRAMEBUFFER, producer->framebuffer);
    functions->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, frame->storage->texture, 0);
    if (functions->glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        functions->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
        return std::unexpected(QStringLiteral("Create the owned CEF RGBA GPU render target"));
    }
    functions->glBindTexture(GL_TEXTURE_2D, imported.texture);
    functions->glViewport(0, 0, frame->size.width(), frame->size.height());
    functions->glDisable(GL_BLEND);
    functions->glDisable(GL_DEPTH_TEST);
    functions->glDisable(GL_SCISSOR_TEST);
    functions->glDisable(GL_CULL_FACE);
    functions->glDisable(GL_DITHER);
    functions->glUseProgram(producer->program);
    functions->glUniform2i(producer->originLocation, visibleRect.x(), visibleRect.y());
    functions->glBindVertexArray(producer->vertexArray);
    QElapsedTimer elapsed;
    elapsed.start();
    functions->glDrawArrays(GL_TRIANGLES, 0, 3);
    // Insert a GPU-side fence and flush without stalling the GUI thread on Mesa/AMD/Intel.
    // The consumer render context orders its sampling via glWaitSync on this fence.
    // NVIDIA proprietary drivers lack cross-process implicit DMA-BUF sync, so wait with a
    // bounded fence timeout before returning the borrowed DMA-BUF to Chromium.
    const GLsync writeFence = functions->glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (producer->nvidiaVendor && writeFence) {
        constexpr GLuint64 kNvidiaSyncTimeoutNs = 50'000'000ULL;
        const GLenum waitStatus =
            functions->glClientWaitSync(writeFence, GL_SYNC_FLUSH_COMMANDS_BIT, kNvidiaSyncTimeoutNs);
        if (waitStatus == GL_TIMEOUT_EXPIRED || waitStatus == GL_WAIT_FAILED)
            qWarning() << "[cef-activities] NVIDIA DMA-BUF fence wait returned" << Qt::hex << waitStatus;
    } else {
        functions->glFlush();
    }
    {
        std::scoped_lock lock(frame->storage->mutex);
        if (frame->storage->writeFence)
            functions->glDeleteSync(frame->storage->writeFence);
        frame->storage->writeFence = writeFence;
        if (!writeFence)
            frame->storage->reusable = false;
    }
    const auto copyError = functions->glGetError();
    functions->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    if (copyError != GL_NO_ERROR)
        return std::unexpected(
            QStringLiteral("Copy the CEF DMA-BUF GPU image failed (GL 0x%1)").arg(QString::number(copyError, 16)));
    if (elapsed.elapsed() >= 16)
        qWarning() << "[cef-activities] DMA-BUF GPU frame copy waited" << elapsed.elapsed() << "ms";
    return std::shared_ptr<const CefActivityGpuFrame>(new CefActivityGpuFrame(std::move(frame)));
}

CefActivityGpuFrame::CefActivityGpuFrame(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl)) {}
CefActivityGpuFrame::~CefActivityGpuFrame() = default;
QSize CefActivityGpuFrame::size() const { return m_impl->size; }

std::expected<std::unique_ptr<CefActivityGpuTexture>, QString> CefActivityGpuFrame::import(QQuickWindow* window) const {
    if (!window || !window->rendererInterface() ||
        window->rendererInterface()->graphicsApi() != QSGRendererInterface::OpenGL)
        return std::unexpected(QStringLiteral("CEF DMA-BUF composition requires the Qt Quick OpenGL renderer"));
    auto* current = QOpenGLContext::currentContext();
    const auto& producer = m_impl->storage->owner->producer;
    if (!current || !producer || !QOpenGLContext::areSharing(current, producer->context))
        return std::unexpected(QStringLiteral("Qt Quick does not share the CEF OpenGL GPU texture context"));
    auto imported = std::make_unique<CefActivityGpuTexture::Impl>();
    imported->storage = m_impl->storage;
    {
        std::scoped_lock lock(imported->storage->mutex);
        if (imported->storage->writeFence)
            current->extraFunctions()->glWaitSync(imported->storage->writeFence, 0, GL_TIMEOUT_IGNORED);
    }
    imported->texture.reset(QNativeInterface::QSGOpenGLTexture::fromNative(imported->storage->texture,
                                                                           window,
                                                                           m_impl->size,
                                                                           QQuickWindow::TextureHasAlphaChannel));
    if (!imported->texture)
        return std::unexpected(QStringLiteral("Qt Quick rejected the owned CEF OpenGL RGBA texture"));
    return std::unique_ptr<CefActivityGpuTexture>(new CefActivityGpuTexture(std::move(imported)));
}

CefActivityGpuTexture::CefActivityGpuTexture(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl)) {}
CefActivityGpuTexture::~CefActivityGpuTexture() = default;
QSGTexture* CefActivityGpuTexture::texture() const { return m_impl->texture.get(); }
