# Энкод и декод стримов Driscord

Состояние рабочего дерева на 15 октября 2026 года: базовый commit `73876e0c` и незакоммиченная переработка zero-copy. Схема описывает трансляцию экрана, её звук, камеру и микрофон. Ссылки на исходники относительные, `#L` указывает номер строки в этом снимке кода.

Медиа проходит между клиентами и LiveKit SFU. API проверяет доступ и проксирует сигналинг. Без сохранённых настроек энкодер имеет значение `auto`: лучший аппаратный энкодер, захват через GPU и аппаратный декодер. Сохранённый выбор, включая `software` (полностью CPU-путь), не меняется. Декод на всех платформах идёт через FFmpeg из Qt kit и шов `FfmpegFrames`, а Qt рисует GPU-кадр через `QHwVideoBuffer` и один `GpuFrameReader` на каждый QRhi. На Windows захват, энкод и показ идут через GPU без CPU-копий: кадр WGC кодируется прямо из поверхности захвата, D3D11VA отдаёт кадр общей NV12-текстурой, а локальный предпросмотр стримящего при совпадении адаптеров рисует видеопроцессор в общий NV12-слот. На Linux VA-API (Intel/AMD) экспортирует поверхность как DMA-BUF и импортирует её через EGL без копий (на X11/GLX остаётся чтение в CPU), а NVDEC через FFmpeg даёт одну копию CUDA → GL на потоке рендера. На macOS VideoToolbox отдаёт `CVPixelBuffer` в `CVMetalTextureCache` без копий; AV1 там не декодируется аппаратно, поэтому зрители macOS предпочитают H.264. Камера: MJPEG декодируется libyuv прямо в пулированный I420, NV12 остаётся NV12 до VP8. Самые приоритетные изменения: пересмотреть статический битрейт, запрашивать качество по размеру плитки и перенести zero-copy на сторону захвата и энкода Linux и macOS (этап F, запланирован).

Это анализ реализации. Приведённые бюджеты рассчитаны из параметров кода; ускорение и фактический сетевой трафик здесь не измерены.

Видео проходит следующий путь. BGRA означает исходные пиксели экрана. I420 и NV12 означают два способа хранения YUV 4:2:0. Simulcast означает несколько независимых потоков одного изображения в разных разрешениях.

```mermaid
flowchart TD
    UI["ShareDialog: источник, разрешение, FPS, звук"] --> START["LocalMedia → ScreenSharing"]
    START --> CAP{Захват экрана}
    CAP -->|"Windows, WGC и подходящий GPU (режим auto)"| TEX["dcapture WGC: D3d11Surface (lease IDirect3D11CaptureFrame), пул 5"]
    CAP -->|"Wayland + NVENC"| PW["dcapture PipeWire DMA-BUF → EGL/GL NV12 BT.709 → CUDA-слот"]
    CAP -->|"macOS + VideoToolbox, экран или окно"| SCK["dcapture ScreenCaptureKit: 420v CVPixelBuffer нужного размера"]
    CAP -->|"CPU / X11 / software / fallback"| BGRA["dcapture CPU BGRA (X11 XDamage/XShm, PipeWire SHM, Windows WGC/DXGI/GDI, SCK CPU)"]
    TEX --> NATIVE["Native frame: limits, crop, scale на GPU"]
    PW --> NATIVE
    SCK --> NATIVE
    BGRA --> I420["Scale BGRA до пресета → один BGRA→I420 → crop, scale"]
    NATIVE --> FACTORY["WebRTC SimulcastEncoderAdapter"]
    I420 --> FACTORY
    NATIVE -.->|"software encoder или CPU input"| MAPPED["GetMappedFrameBuffer NV12: один readback на кадр"]
    MAPPED -.-> FACTORY
    FACTORY --> HW["NVENC / MF: общий NV12 видеопроцессора; NVENC: CUDA-слот; VideoToolbox: CVPixelBuffer SCK; VAAPI"]
    FACTORY --> SW["Встроенный software encoder WebRTC"]
    HW -.->|"Ошибка или timeout"| SW
    HW --> SEND["AV1 или H.264: независимые q/h/f encoders"]
    SW --> SEND
    SEND --> RTP["WebRTC: RTP/RTCP, pacing, congestion control, SRTP"]
    RTP --> SFU["LiveKit SFU: выбор кодека и слоя для зрителя"]
    SFU --> RECV["Subscriber WebRTC: SRTP, RTP assembly, jitter, decode scheduling"]
    RECV --> DEC{DecoderFactory}
    DEC -->|"Windows"| D3D11VA["FFmpeg D3D11VA на адаптере рендера Qt"]
    D3D11VA --> RING["Одна GPU-копия в общий NV12 ring + shared D3D11 fences"]
    DEC -->|"Linux, Intel/AMD"| VAAPI["FFmpeg VA-API на DRM render node рендера"]
    VAAPI --> DMABUF["Поверхность → DMA-BUF: без копий, lease на surface"]
    DEC -->|"Linux, NVIDIA"| CUDA["FFmpeg NVDEC (CUDA-кадр)"]
    DEC -->|"macOS"| VTB["FFmpeg VideoToolbox: CVPixelBuffer, без копий"]
    RING --> GPUVIEW["GpuVideoFrameView: GpuFrame с тегом GpuFrameBackend"]
    DMABUF --> GPUVIEW
    CUDA --> GPUVIEW
    VTB --> GPUVIEW
    GPUVIEW --> READER["VideoSinks → QHwVideoBuffer::mapTextures → GpuFrameReader одного QRhi"]
    READER -->|"D3D11: shared NV12 + fence"| QHW["QML VideoOutput"]
    READER -->|"GL: EGLImage из DMA-BUF + GL fence; CUDA → GL: одна копия"| QHW
    READER -->|"Metal: CVMetalTextureCache"| QHW
    DEC --> SOFTDEC["Software decoder → CPU frame"]
    D3D11VA -.->|"Software fallback"| SOFTDEC
    VAAPI -.->|"Software fallback"| SOFTDEC
    CUDA -.->|"Software fallback"| SOFTDEC
    VTB -.->|"Software fallback"| SOFTDEC
    SOFTDEC --> SINK["DecodedVideoSink → frame view с keep_alive"]
    SINK --> QT["VideoSinks → QVideoFrame → QVideoSink → QML VideoOutput"]
    GPUVIEW -.->|"Нет reader (software RHI, X11/GLX, другой адаптер, ToI420)"| READBACK2["GpuFrame::read_back: CPU NV12"]
    READBACK2 --> QT
```

При сбое аппаратного кодировщика клиент использует встроенный программный. Для камеры публикуется VP8. Для зрителей без поддержки основного кодека экрана (HYBRIDTILE1 или AV1) отправитель по запросу LiveKit запускает H.264 на том же источнике с тем же идентификатором трансляции. Кодировщик HYBRIDTILE1 объявляет режим `L1T1`, чтобы WebRTC разрешал менять битрейт и приостанавливать основной поток, в том числе до подключения первого зрителя.

В настольном клиенте «Ускорение видео» задаёт устройство, а «Кодировщик трансляции» задаёт предпочтительный формат. Клиент сохраняет эти настройки раздельно. При старте новой трансляции [автоматический выбор](../client/core/media/video/screen/sharing_state.cpp) отдаёт приоритет аппаратному AV1, затем HYBRIDTILE1 с базовым слоем H.264, затем обычному H.264. Если выбран CPU или аппаратный кодировщик недоступен, клиент предпочитает программный AV1. При ручном выборе AV1 на устройстве только с H.264 кодирование выполняет CPU. В сборке без H.264 доступны только «Авто» и AV1.

При [публикации](../client/core/media/livekit_publish.cpp) клиент учитывает список кодеков сервера. Если сервер не прислал ни одного видеокодека, клиент предполагает поддержку AV1 и H.264 для совместимости со старыми версиями. При явном списке без общего формата публикация видео завершается с ошибкой. Резервный H.264 для зрителей доступен, если его поддерживают и отправитель, и сервер.

Если кадр HYBRIDTILE1 содержит только видео, [декодер](../client/core/media/video/codecs/hybrid_rtp.cpp) передаёт буфер H.264 прямо на вывод. Для наложения тайлов TC44 нужна сборка кадра в BGRA.

При автоматическом выборе кодека [клиент зрителя](../client/core/media/livekit_client.cpp) может один раз за время жизни видеодорожки переключить её с HYBRIDTILE1 на объявленный резервный H.264. Для этого [два последовательных замера](../client/core/media/video/screen/playout.cpp) должны показать перегрузку декодера: при задержке буфера от 150 мс выше целевой это загрузка от 70 % с отставанием от темпа RTP либо с чистым превышением бюджета темпа приёма (от 125 % времени интервала при отставании декодирования от приёма, потерях до 1 % и ниже 8 NACK/с), либо загрузка от 45 % (от 35 мс на кадр или при том же превышении бюджета темпа) со сбросом кадров без снижения задержки или с растущей очередью от 500 мс (рост от 150 мс при отставании декодирования от приёма); при чистой сети также срабатывает массовый сброс кадров (от 25 % и не меньше 2 кадров) при загрузке от 45 % и медленном декодировании. Клиент переподписывается только на видео после согласования снятия прежней дорожки. Звук остаётся подключённым, разрешение и частота кадров трансляции сохраняются.

Для переключения LiveKit должен выбирать кодек по ответу SDP для конкретного MID. Если сервер отклоняет H.264 или видимая дорожка не выдаёт первый кадр за время согласования, клиент возвращается к HYBRIDTILE1.

В нашей версии LiveKit сервер учитывает согласованный кодек каждого зрителя. Если экран смотрят только через H.264, после начальной проверки спроса AV1 приостанавливается. Когда подключается зритель AV1, сервер запрашивает AV1 ещё до первого пакета этого кодека. H.264 продолжает работать, идентификатор трансляции сохраняется. После выхода последнего зрителя AV1 сервер снова приостанавливает этот кодек. Начальная проверка занимает до 10 секунд, задержка перед отключением (`video.dynacast_pause_delay`) по умолчанию составляет 5 секунд.

В [статистике отправителя](../client/core/media/video/screen/stats.cpp) строка «Кодек» перечисляет потоки с активностью за интервал измерения. Целевой битрейт суммируется по этим потокам. Например, в 2K60 это около 25,89 Мбит/с для двух кодеков и 16,18 Мбит/с для одного H.264.

Запуск, захват и подготовка кадров привязаны к следующим точкам кода.

| Этап | Реальное поведение | Код |
|---|---|---|
| Настройка стрима | `goLive()` передаёт источник, ограничение разрешения, FPS и параметры звука | [ShareDialog.qml](../client/qml/calls/ShareDialog.qml#L306) |
| Команда ядру | UI selection преобразуется в `CaptureSelection` и `SharingRequest` | [LocalMedia.cpp](../client/app/media/LocalMedia.cpp#L234) |
| Старт | Запускается захват видео, затем звука. Если запрошенный звук не удалось открыть, видео тоже останавливается | [sharing.cpp](../client/core/media/video/screen/sharing.cpp#L205) |
| Публикация | Session публикует screen source и выбранный FPS. Если размеры неизвестны, LiveKitClient ждёт первый кадр | [session.cpp](../client/core/call/session/session.cpp), [livekit_publish.cpp](../client/core/media/livekit_publish.cpp), [ожидание размеров](../client/core/media/livekit_publish.cpp) |
| Windows GPU capture | При доступном WGC и подходящем аппаратном устройстве (энкодер не `software`) `dcapture` отдаёт `D3d11Surface`, который оборачивается в `D3d11FrameBuffer`. Есть переход на CPU capture | [capture.cpp](../client/core/media/video/screen/windows/capture.cpp), [dcapture_bridge.cpp](../client/core/media/video/screen/dcapture_bridge.cpp) |
| Владение WGC texture | Кадр кодируется прямо из поверхности WGC: `D3d11FrameBuffer` держит `dcapture` lease (`IDirect3D11CaptureFrame`) в слоте (`kCaptureTextureSlots`). Если видеопроцессор не принимает поверхность захвата как вход, маршрут переключается на копирование: `CopySubresourceRegion` в собственный slot | [wrap_dcapture_d3d11_surface](../client/core/media/video/screen/dcapture_bridge.cpp), [D3d11TexturePool](../client/core/media/video/gpu/windows/d3d11_frame_buffer.cpp) |
| Windows CPU capture | `dcapture` (`WgcBackend` / `DxgiBackend` / `GdiBackend`) отдаёт CPU BGRA с каскадным fallback при ошибках | [capture.cpp](../client/core/media/video/screen/windows/capture.cpp) |
| Linux capture | `dcapture` использует X11 XShm/Composite/Damage для экранов и окон, а на Wayland использует XDG Portal + PipeWire. С NVENC `dcapture` отдаёт DMA-BUF с explicit sync и early release; `CudaDmaBufConverter` импортирует буфер через EGL (GBM-дисплей на render node GPU NVENC), одним GL-проходом делает crop, box-уменьшение до размера энкода и BGRA → NV12 BT.709 limited, затем CUDA-GL interop копирует результат в CUDA-слот и освобождает буфер через `on_gpu_consumed(-1)`. MemFd, потеря NVENC и `software` идут через CPU BGRA | [capture.cpp](../client/core/media/video/screen/linux/capture.cpp), [dcapture_bridge.cpp](../client/core/media/video/screen/dcapture_bridge.cpp), [cuda_dmabuf_converter.cpp](../client/core/media/video/gpu/linux/cuda_dmabuf_converter.cpp) |
| macOS capture | На macOS 12.3+ `dcapture` использует ScreenCaptureKit для экранов и окон: при VideoToolbox отдаётся `CvPixelSurface` (`420v`, BT.709, с курсором), который оборачивается в `CvPixelFrameBuffer` и уходит в `VTCompressionSessionEncodeFrame` без копий; при `software` отдаётся CPU BGRA. Legacy WebRTC capturer используется только на macOS < 12.3 | [capture.cpp](../client/core/media/video/screen/macos/capture.cpp), [dcapture_bridge.cpp](../client/core/media/video/screen/dcapture_bridge.cpp) |
| Native input энкодеров | Энкодер берёт native-кадр без CPU-прохода только целиком и со своего устройства: NVENC Linux регистрирует CUDA-слот как `CUDADEVICEPTR` один раз на (ревизию пула, слот) в общем primary-контексте; VideoToolbox - весь `CVPixelBuffer`. Остальное читается один раз как NV12 | [NVENC](../client/core/media/video/codecs/nvenc_encoder.cpp#L401), [CudaFrameBuffer](../client/core/media/video/gpu/linux/cuda_frames.cpp#L217) |
| CPU preprocessing | Целевой размер вычисляется один раз. BGRA масштабируется `ARGBScale` до пресета (если кадр больше), затем выполняется единственное преобразование BGRA → I420 в `convert_pool_`. Crop и scale от adaptation идут в отдельный `adapt_pool_` | [submit_bgra](../client/core/media/video/screen/video_source.cpp#L74), [convert_frame](../client/core/media/video/video_source.cpp#L98), [adapt_pool_](../client/core/media/video/video_source.cpp#L140) |
| GPU preprocessing | Ограничение размера и WebRTC adaptation применяются к native frame. `CropAndScale` создаёт native view без CPU readback на этом шаге | [submit_native](../client/core/media/video/screen/video_source.cpp#L141), [D3d11FrameBuffer](../client/core/media/video/gpu/windows/d3d11_frame_buffer.cpp#L646) |
| Камера | Кадры `CameraFrameView` приходят из Qt Multimedia. MJPEG декодируется libyuv `MJPGToI420` прямо в пулированный I420 буфер (без `QImage`); NV12 остаётся NV12 через adaptation в отдельных пулах и уходит в VP8 без конвертации в I420 | [MJPGToI420](../client/core/media/video/video_source.cpp#L49), [NV12 pool](../client/core/media/video/video_source.cpp#L107), [camera source](../client/core/media/video/camera/video_source.cpp#L54) |
| Передача WebRTC | `OnFrame` получает timestamp, rotation, color space и content type `SCREENSHARE`. Для экрана denoising выключен | [video/video_source.cpp](../client/core/media/video/video_source.cpp#L158), [screen flags](../client/core/media/video/screen/video_source.cpp#L61) |
| Нет нового кадра | Texture-путь без нового кадра WGC, PipeWire или ScreenCaptureKit и CPU-кадр с пустым `updated_region` (XDamage, WGC zero-hertz) не преобразуются заново: повторяется held frame, не чаще интервала idle heartbeat | [NoFrame](../client/core/media/video/screen/windows/capture.cpp#L239), [пустой damage](../client/core/media/video/screen/video_source.cpp#L612), [repeat_idle_frame](../client/core/media/video/screen/video_source.cpp#L357), [интервал](../client/core/media/media_config.hpp#L33) |
| Скрытый источник или stall | Held frame повторяется с интервалом 500 мс; порог stall составляет 1 секунду | [capture_hold.cpp](../client/core/media/video/screen/capture_hold.cpp#L27), [media_config.hpp](../client/core/media/media_config.hpp#L31) |

Локальный предпросмотр и миниатюра стрима имеют отдельных получателей и независимые таймеры. Локально по умолчанию показывается до 1280×720 при 30 FPS. Можно включить исходное разрешение и выбрать предел FPS или частоту захвата. Запрос миниатюры для наведения или другого участника сохраняет локальный маршрут через GPU. Миниатюра ограничена 960×540 и 15 FPS. На статичном экране источник повторяет готовую миниатюру для поздно подключившихся зрителей. При остановке захвата кэш сбрасывается. См. [расписание](../client/core/media/video/screen/video_source.cpp), [маршруты](../client/core/media/video/screen/capture_routes.cpp), [публикацию](../client/core/call/session/session.cpp) и [лимиты](../client/core/media/media_config.hpp).

| Захват | Локальный показ | Миниатюра |
|---|---|---|
| [Windows WGC](../client/core/media/video/screen/windows/capture.cpp) | При совпадении адаптеров D3D11 рисует в общий NV12-слот. При разных адаптерах или ошибке используется BGRA | Второй [D3d11PreviewReader](../client/core/media/video/gpu/windows/d3d11_frame_buffer.cpp) уменьшает кадр перед чтением с GPU. Очереди чтения независимы |
| [Wayland с NVENC](../client/core/media/video/screen/linux/capture.cpp) | На том же устройстве используется CUDA-слот захвата. Рендер копирует CUDA → GL | [EGL-конвертер](../client/core/media/video/gpu/linux/cuda_dmabuf_converter.cpp) рисует в отдельный небольшой буфер при том же импорте DMA-BUF. Если миниатюра запрошена после остановки обновлений или чтение не удалось, используется сохранённый NV12-кадр |
| [macOS ScreenCaptureKit](../client/core/media/video/screen/macos/capture.cpp) | IOSurface через CVMetalTextureCache | [VideoToolbox](../client/core/media/video/gpu/macos/cv_pixel_frame.cpp) масштабирует и конвертирует исходный CVPixelBuffer прямо в BGRA-буфер превью. При отказе остаётся путь через NV12 и libyuv |
| [CPU](../client/core/media/video/screen/video_source.cpp) | `dcapture` передаёт `CpuBgraSurface` с `keep_alive` в `BgraVideoFrameView`; во время idle при простое сохраняется собственная копия последнего кадра без удержания буферов бэкенда | При одновременной выдаче оба получателя используют один BGRA-буфер. [Уменьшение](../client/core/media/video/screen/capture_preview.cpp) выполняется в рабочем потоке, если кадр ещё превышает лимит |

Энкодер выбирается из сохранённых настроек. При пустых настройках используется `auto`: `HardwareEncoding` ищет лучший аппаратный энкодер (NVENC, затем Media Foundation, VAAPI или VideoToolbox) и при отсутствии такого остаётся на software; одновременно включаются захват через GPU и аппаратный декодер. Явный `software` сохраняется и означает полностью CPU-путь без аппаратного декодера. Старая настройка `video/hardwareAcceleration` без явного энкодера читается как `nvenc` или `software`. Software выбирает экранный AV1. MF, VAAPI и VideoToolbox выбирают H.264 при наличии software H.264 fallback. NVENC выбирает AV1, либо H.264, если устройство не умеет AV1 encode, но умеет H.264. Проверка устройства и выбор кодека находятся в [probe_auto](../client/core/media/video/codecs/linux/device_discovery.cpp), [screen_codec](../client/core/media/video/codecs/hardware_encoding.cpp), [VideoSettingsStore.cpp](../client/app/storage/VideoSettingsStore.cpp#L70), [значение по умолчанию](../client/core/media/runtime.hpp#L49).

| Энкодер | Путь пикселей | Настройки и fallback | Код |
|---|---|---|---|
| NVENC, Windows native | BGRA native view → общий NV12 (видеопроцессор, кэш на кадр) → register/map → NVENC. При отказе общего NV12 используется кольцо `D3d11EncoderInput` | AV1 Profile 0 или H.264. P4, UltraLowLatency, CBR, zero reorder, без B-frame reorder. GOP бесконечный, keyframe по запросу | [native input](../client/core/media/video/codecs/nvenc_encoder.cpp#L385), [инициализация](../client/core/media/video/codecs/nvenc_encoder.cpp#L252) |
| NVENC, CPU input | I420 → `I420ToNV12` в input buffer → NVENC | Rate update через reconfigure; ошибка/timeout позволяет software fallback | [CPU input](../client/core/media/video/codecs/nvenc_encoder.cpp#L338), [SetRates](../client/core/media/video/codecs/nvenc_encoder.cpp#L316) |
| Media Foundation, Windows | Native BGRA → общий NV12 → IMFSample → hardware H.264 MFT; кольцо NV12 создаётся только если общий кэш недоступен. Для CPU input сначала I420 → NV12 staging → GPU upload. Битстрим копируется один раз в `EncodedImageBuffer` вместе с sequence header | [native encode](../client/core/media/video/codecs/windows/mf_encoder.cpp#L475), [CPU upload](../client/core/media/video/codecs/windows/mf_encoder.cpp#L354), [копия битстрима](../client/core/media/video/codecs/windows/mf_encoder.cpp#L442), [codec config](../client/core/media/video/codecs/windows/mf_encoder.cpp#L90) |
| VAAPI, Linux | CPU I420 → `I420ToNV12` прямо в отображённую (`av_hwframe_map`) поверхность VA-API → `h264_vaapi`; промежуточного NV12-кадра и `av_hwframe_transfer_data` нет | libavcodec не меняет rates открытой сессии: смена bitrate/FPS закрывает её и открывает заново. FFmpeg загружается общим `load_ffmpeg_api` | [encode](../client/core/media/video/codecs/linux/vaapi_encoder.cpp#L160), [set_rates](../client/core/media/video/codecs/linux/vaapi_encoder.cpp#L55) |
| VideoToolbox, macOS | CPU I420 → NV12 в CVPixelBuffer → VTCompressionSession. Битстрим читается из `CMBlockBuffer` по указателю и один раз копируется в `EncodedImageBuffer` | RealTime. Сессия пересоздаётся при изменении rates; `CompleteFrames` вызывается в encode | [encode](../client/core/media/video/codecs/macos/videotoolbox_encoder.cpp#L316), [RealTime](../client/core/media/video/codecs/macos/videotoolbox_encoder.cpp#L176) |
| Software WebRTC | CPU frame либо native frame через `GetMappedFrameBuffer(NV12)`: staging-текстура отображается без копии в CPU, один readback на кадр делят AV1 и H.264 backup, для OpenH264 NV12 → I420 в пуле | Та же публикация и тот же выбранный кодек при fallback. Камера использует VP8 | [GetMappedFrameBuffer](../client/core/media/video/gpu/windows/d3d11_frame_buffer.cpp#L635), [map_nv12](../client/core/media/video/gpu/windows/d3d11_frame_buffer.cpp#L430), [to_i420](../client/core/media/video/gpu/windows/d3d11_frame_buffer.cpp#L499), [factory.cpp](../client/core/media/video/codecs/factory.cpp#L130), [publication policies](../client/core/media/livekit_tracks.hpp#L22) |

Видеопроцессор D3D11 кэширует input/output views по текстурам (`inputs_`, `outputs_` в `D3d11Converter`), поэтому один и тот же слот не создаёт view заново: [views](../client/core/media/video/gpu/windows/d3d11_frame_buffer.cpp#L200), общий NV12 кэш: [shared_nv12](../client/core/media/video/gpu/windows/d3d11_frame_buffer.cpp#L342).

`SimulcastEncoderAdapter` создаёт отдельные instances для слоёв. Текущие RTP encodings имеют `scalability_mode="L1T1"`, то есть здесь нет многослойного SVC внутри одного encode instance: [factory.cpp](../client/core/media/video/codecs/factory.cpp#L130), [publication_encodings](../client/core/media/livekit_tracks.cpp#L214). Hardware initialization deadline составляет 3 секунды и действует также на первый кадр сессии, frame deadline 200 мс: [media_config.hpp](../client/core/media/media_config.hpp#L54).

Настройки публикации и качества сейчас следующие.

| Источник или параметр | Значение | Код |
|---|---|---|
| Screen FPS | По умолчанию 60. Из 15, 30, 60, 120, 144, 160 и 240 FPS десктопный клиент предлагает значения в пределах лимита пресета и частоты самого быстрого монитора, на котором помещается это разрешение. Например, для 4K 60 Гц и 1080p 144 Гц доступны 2K до 60 FPS и 1080p до 144 FPS. | [Пресеты](../shared/config.hpp), [фильтр частот](../client/core/media/video/screen/sharing_state.cpp), [запуск и изменение](../client/app/media/LocalMedia.cpp) |
| Screen resolution | Пресеты 360p, 480p, 720p, 1080p, 2K, 4K. UI фильтрует список по мониторам и по умолчанию выбирает первый, самый большой доступный | [config.hpp](../shared/config.hpp#L20), [LocalMedia.cpp](../client/app/media/LocalMedia.cpp#L85), [ShareDialog.qml](../client/qml/calls/ShareDialog.qml#L142) |
| Screen | Один AV1/H.264 encoding в выбранном разрешении, без simulcast; `L1T1` | [policy](../client/core/media/livekit_tracks.hpp), [encodings](../client/core/media/livekit_tracks.cpp) |
| Camera | VP8, `q/h/f` со scale 4/2/1; capture ограничен 1280×720 и 30 FPS | [policy](../client/core/media/livekit_tracks.hpp#L35), [camera source](../client/core/media/video/camera/video_source.cpp#L74), [config.hpp](../shared/config.hpp#L39) |
| Microphone | Opus, 64 кбит/с | [policy](../client/core/media/livekit_tracks.hpp#L32) |
| Screen audio | Отдельный stereo Opus track, 128 кбит/с, DTX выключен | [policy](../client/core/media/livekit_tracks.hpp#L33), [AddTrackRequest](../client/core/media/livekit_tracks.cpp#L147) |
| Default bitrate mode | `Static` | [enums.hpp](../client/core/media/enums.hpp#L24), [loadBitrateMode](../client/app/storage/VideoSettingsStore.cpp#L40) |

Выбранный FPS задаёт ограничение, а фактический FPS зависит от источника, устройства, кодека и сети. В частности, software OpenH264 ограничивает вход до 60 FPS; проверка выше 60 FPS использует AV1: [test_livekit_media.cpp](../client/tests/core/integration/test_livekit_media.cpp#L1629).

Бюджет экрана зависит от разрешения, выбранного FPS и кодека. Один кодек получает до 30 Мбит/с. Одновременно активные AV1 и H.264 делят до 32 Мбит/с. Явный лимит канала ограничивает их сумму.

```text
desired = min(30 000 000,
              30 000 000 × min(1, width × height / (3840 × 2160))^0.75
                         × (min(FPS, 240) / 120)^0.75 × codec_factor)
codec_factor = 1 для AV1, 5/3 для H.264

ceiling = min(32 000 000, лимит канала в бит/с, если задан)
desired_i = min(desired_i, ceiling)
total = сумма активных desired
если total <= ceiling, cap_i = desired_i
иначе
    cap_H264 = floor(ceiling × desired_H264 / total)
    если ceiling = 32 000 000 и desired_H264 = 30 000 000
        cap_H264 = max(cap_H264, 18 000 000)
    cap_AV1 = ceiling - cap_H264
```

Формулы находятся в `max_screen_bitrate_bps` и `limit_screen_bitrate` в [livekit_tracks.cpp](../client/core/media/livekit_tracks.cpp), константы в [config.hpp](../shared/config.hpp). FPS берётся из `RtpEncodingParameters.max_framerate`, поэтому сохраняется при dynacast и смене режима битрейта. Нестандартные и портретные размеры рассчитываются по площади кадра. Неположительные размеры/FPS дают нулевой бюджет.

Желаемые бюджеты AV1, Мбит/с, до разделения между кодеками:

| Разрешение | 15 FPS | 30 FPS | 60 FPS | 120 FPS | 144 FPS | 160 FPS | 240 FPS |
|---|---:|---:|---:|---:|---:|---:|---:|
| 4K | 6,31 | 10,61 | 17,84 | 30,00 | - | - | - |
| 2K | 3,44 | 5,78 | 9,71 | 16,33 | 18,73 | 20,26 | - |
| 1080p | 2,23 | 3,75 | 6,31 | 10,61 | 12,16 | 13,16 | 17,84 |
| 720p | 1,21 | 2,04 | 3,44 | 5,78 | 6,63 | 7,16 | 9,71 |
| 480p | 0,66 | 1,11 | 1,88 | - | - | - | - |
| 360p | 0,43 | 0,73 | - | - | - | - | - |

В 4K60 по отдельности AV1 получает до 17,84 Мбит/с, H.264 до 29,73 Мбит/с. При совместной передаче без лимита канала в 4K60 и 2K120 они получают 12 и 20 Мбит/с соответственно. В 4K120 клиент оставляет H.264 минимум 18 Мбит/с из общего бюджета 32 Мбит/с, в том числе для слегка обрезанных окон. На AV1 остаётся 14 Мбит/с. При явном лимите канала 30 Мбит/с оба получают по 15 Мбит/с в 4K120. После отключения одного кодека клиент пересчитывает бюджет оставшегося.

В `Static` для каждого активного кодека экрана клиент выставляет `min_bitrate = max_bitrate = cap`. В `Adaptive` минимумы сняты. В обоих режимах действует общий лимит канала для всех активных кодеков экрана. Клиент сначала уменьшает бюджет одного кодека, затем увеличивает бюджет другого. Долю H.264 он резервирует до создания отправителя. Для экрана [apply_video_bitrates](../client/core/media/livekit_publish.cpp) задаёт `degradation_preference = DISABLED`, для камеры - `BALANCED`.

В `Static` минимум на PeerConnection отправителя складывается из битрейта видео экрана, звуковых дорожек и запаса 10% от битрейта видео. В нашей версии LiveKit лимит `limit.publish_bitrate_by_source.screen_share` по умолчанию составляет 32 Мбит/с для всех демонстраций одного участника. Явная настройка сервера имеет приоритет. Служебные пакеты, повторные передачи, звук и камера входят в общий лимит участника 42 Мбит/с. Камера имеет отдельный максимум 2 Мбит/с при 720p, который уменьшается с площадью кадра.

Публикация и отключение звука микрофона сами по себе не меняют режим экрана. [ScreenVoiceProtection](../client/core/media/livekit_tracks.cpp) проверяет свежие отчёты RTCP о микрофоне отправителя. При потерях от 5% или средней задержке отправки пакетов микрофона от 60 мс клиент временно снимает минимумы экрана и PeerConnection. WebRTC может снизить битрейт в пределах прежнего максимума.

При одновременной отправке двух кодеков в `Static` клиент отдельно проверяет свежие отчёты RTCP по обеим видеодорожкам. Если у одной из них потери достигли 5% за один замер или 2% в двух замерах подряд, [DualScreenProtection](../client/core/media/livekit_tracks.cpp) временно снимает минимумы обеих дорожек и PeerConnection. Общий потолок на это время составляет 28,8 Мбит/с вместо 32. Клиент сохраняет пропорцию между кодеками и учитывает более низкий лимит канала. Настройки пользователя остаются прежними.

Когда оценка исходящей полосы покрывает бюджет видео и звука для текущего разрешения и FPS или отсутствует, защита микрофона снимается после 6 секунд передачи с задержкой отправки до 20 мс, защита двух кодеков после 10 секунд передачи по обеим дорожкам. В обоих случаях нужны свежие отчёты RTCP с потерями до 1%. Отключение второго кодека снимает его ограничение сразу.

Если оценка остаётся низкой в `Static`, [ScreenBitrateRecovery](../client/core/media/livekit_tracks.cpp) после 4 секунд стабильной передачи начинает повышать только минимум PeerConnection. Шаг составляет до 25% и не более 3 Мбит/с каждые 2 секунды. Клиент проверяет оба активных кодека и микрофон. Видео должно занимать от 85% проверяемого битрейта и прибавить хотя бы треть шага. При задержке кодека клиент даёт ему ещё один замер. Временный минимум ограничен суммой текущих максимумов экрана и 95% штатного бюджета. После 6 секунд подтверждённой передачи на последней ступени возвращаются фиксированные минимумы. Изменение бюджета, в том числе при смене FPS, сбрасывает проверку.

Потери или повторные передачи видео выше 1%, средняя задержка отправки свыше 20 мс для микрофона или 40 мс для видео, рост RTT более чем на 60 мс или падение оценки полосы более чем на 15% снимают временный минимум. Повторный отчёт не продвигает проверку. Если свежих данных нет 5 секунд, клиент отменяет повышение.

У каждого зрителя [ScreenPlayout](../client/core/media/video/screen/playout.cpp) выбирает минимальную задержку воспроизведения экрана. На стабильной сети ориентир составляет от 15 до 25 мс, при умеренных потерях от 35 до 50 мс, на нестабильной сети от 60 до 80 мс. В журнале `screen_playout_min_ms` показывает запрос к WebRTC. Реальная задержка буфера и сквозное время до показа кадра могут быть больше.

При проблемах с сетью каждый новый пропуск кадра или зависание продлевает удержание запаса минимум на 4 секунды. При восстановлении клиент снижает задержку за один отчёт не более чем на 60% межкадрового интервала, округляя шаг вниз до целых миллисекунд в пределах от 1 до 10 мс. При 144 FPS шаг составляет до 4 мс, при 240 FPS до 2 мс. Ограничение действует до последнего шага, чтобы сохранить порядок показа кадров. Для расчёта клиент выбирает более высокую частоту по кратчайшему интервалу RTP и по FPS декодера. Если обе оценки отсутствуют, он использует максимальную поддерживаемую частоту.

При частых повторах на быстрой сети клиент может снизить обычный минимум 60 мс до 54 мс. Для этого нужны RTT до 15 мс, джиттер ниже 8 мс, потери менее 1% и меньше одного запроса повтора на 100 принятых пакетов. Клиент проверяет ритм кадров и время между первым и последним пакетами как минимум у десяти кадров в движении. Если сборка заняла 35 мс или больше, кадр пропущен или изображение зависало, клиент не применяет это снижение. При восстановлении быстрой доставки минимум снижается шагами до 4 мс за отчёт.

Если сеть нестабильна или потери умеренные, клиент учитывает длительные повторы. Нужны хотя бы два NACK и десять замеров сборки за интервал. Если сборка минимум двух кадров заняла от 35 мс, клиент берёт второе по длительности время и добавляет 15 мс на показ. Дополнительный запас растёт постепенно, до общей цели в 120 мс. Разовый выброс не увеличивает этот запас.

В статистике зрителя «Из буфера / декодировано» показывает темп выхода видеокадров из джиттер-буфера и темп декодирования за один интервал. Первый показатель рассчитывается по приросту `jitterBufferEmittedCount`. При отсутствии сопоставимых замеров строка «Приём / декодировано» использует `framesReceived`. В журнале оба счётчика хранятся отдельно. Ни один из них не измеряет частоту обновления экрана.

Для удалённого превью экрана десктопный клиент публикует один VP8-поток до 960×540, 15 FPS и 700 кбит/с. При перегрузке WebRTC отдаёт приоритет частоте кадров. До первого видеокадра зритель может увидеть отдельный JPEG, отправленный по запросу. У камеры и видео активностей остаётся обычный профиль публикации. См. [подготовку превью](../client/core/call/session/previews.cpp) и [профили](../client/core/media/livekit_tracks.hpp).

Для каждого исходного SID и активности используется отдельная комната LiveKit. Источник может публиковать только трек камеры, проверенный зритель может только подписываться. Внутри звонка используется текущий media grant, вне звонка отдельный preview grant и соединение контроля. Сервер каждые две секунды проверяет права, исходный SID и состояние источника.

При закрытии [превью вне звонка](../client/core/call/detached_preview.cpp) клиент пишет в локальный лог `event=video_summary`. Время до первого видеокадра учитывается отдельно. В `decoded_fps` не входят JPEG, повторный показ сохранённого кадра и время скрытого превью.

Сигналинг проверяет доступ, создаёт соединения и согласует публикации.

1. HTTP API проверяет сессию и доступ к каналу, выдаёт адрес gateway и публичный media credential: [Go media handler](../backend/go-api/internal/adapters/inbound/http/media.go#L67).
2. Клиент открывает WebSocket сигналинга с `auto_subscribe=0` и `protocol=17`: [signal_client.cpp](../client/core/signaling/signal_client.cpp).
3. Gateway проверяет credential, выпускает внутренний LiveKit JWT и подключается к SFU. Он проксирует protobuf signaling: [Go RTC handler](../backend/go-api/internal/adapters/inbound/rtc/handler.go#L245), [JWT signer](../backend/go-api/internal/adapters/outbound/livekit/media_signer.go#L42), [gateway transport](../backend/go-api/internal/adapters/inbound/rtc/transport.go#L76).
4. `JoinResponse` даёт ICE servers и relay policy. Клиент создаёт два PeerConnection, publisher и subscriber: [ICE configuration](../client/core/media/livekit_client.cpp), [joined](../client/core/media/livekit_client.cpp).
5. После `AddTrackRequest` и `TrackPublishedResponse` создаётся send-only transceiver с codec preferences и RTP encodings, затем запускается negotiation публикации: [publication request](../client/core/media/livekit_tracks.cpp#L147), [published](../client/core/media/livekit_publish.cpp).
6. Publisher отправляет SDP offer. Subscriber принимает offer SFU и отправляет answer. Первоначальный обмен SDP может происходить раньше публикации; ранний publisher offer при join зависит от `fast_publish` и primary connection. ICE candidates передаются через сигналинг: [join negotiation](../client/core/media/livekit_client.cpp), [SDP exchange](../client/core/media/livekit_client.cpp), [trickle](../client/core/media/livekit_client.cpp).
7. Packetization, pacing, RTP/RTCP, congestion control, ICE/DTLS/SRTP и receive scheduling выполняет Google WebRTC. Общая конфигурация PC включает Unified Plan, MaxBundle, RTCP mux и ALR probing: [peer_connection.cpp](../client/core/media/peer_connection.cpp), [runtime factory](../client/core/media/runtime.cpp).
8. В LiveKit включён `WebRTC-LowLatencyScreenPacing`. На общем транспорте при RTT до 15 мс, без потерь и перегрузки, GoogCC может поднять множитель темпа отправки до 3. Это сокращает время в очереди отправителя. Битрейт кодировщика и размер буфера приёма флаг напрямую не меняет. Явно заданный множитель имеет приоритет.

WebSocket API не переносит видеокадры. При relay медиапуть дополнительно проходит через TURN. Production SFU/TURN конфигурация и выбранный ICE маршрут здесь не установлены; устройство серверной пересылки нельзя описать по одному клиентскому коду.

Управление качеством идёт обратно от зрителя к стримящему.

```mermaid
flowchart LR
    VIEW["Плитка: размер, DPR, zoom, visibility"] --> POLICY["AdaptiveStream: объединение views и priority"]
    POLICY --> SETTINGS["UpdateTrackSettings: disabled, width, height"]
    SETTINGS --> SFU["LiveKit SFU через signaling gateway"]
    SFU --> QUALITY["SubscribedQualityUpdate: codec и quality"]
    QUALITY --> ACTIVE["Dynacast: encoding.active, bitrate, SetParameters"]
    ACTIVE --> ENC["Нужные encoder instances у стримящего"]
```

| Управление | Реальное поведение | Код |
|---|---|---|
| Watch | Микрофон и камера подписываются автоматически политикой клиента. Screen video/audio только у watched identity | [LiveKitTracks::wanted](../client/core/media/livekit_tracks.cpp#L361), [subscription diff](../client/core/media/livekit_client.cpp) |
| Размер плитки | Для camera используется tile size × zoom × DPR. Для screen используется минимум размер всего монитора × DPR, даже у маленькой плитки | [MediaTile.reportViewport](../client/qml/calls/MediaTile.qml#L559) |
| Несколько views | Размеры объединяются по максимальному запросу. Screen учитывает aspect ratio. При отсутствии видимых views отправляется `disabled=true` | [AdaptiveStream::update](../client/core/call/policy/adaptive_stream.cpp#L45) |
| Visibility | Скрытая или свёрнутая плитка отправляет нулевой viewport и отвязывается от sink. Resize debounce уже есть | [visibility](../client/qml/calls/MediaTile.qml#L51), [debounce](../client/qml/calls/MediaTile.qml#L111), [rebindSink](../client/qml/calls/MediaTile.qml#L576) |
| Priority | Voice 1, screen audio 2, pinned screen 3, speaking camera 4, остальные video 5 | [media_config.hpp](../client/core/media/media_config.hpp#L76), [policy](../client/core/call/policy/adaptive_stream.cpp#L45) |
| Wire settings | Изменения преобразуются в protobuf track settings | [update_track_settings](../client/core/media/livekit_client.cpp) |
| Dynacast | Клиент сопоставляет серверные quality enums с RIDs отдельно для кодеков, включает/выключает encodings и пересчитывает bitrate | [apply_dynacast](../client/core/media/livekit_tracks.cpp#L248), [client dynacast](../client/core/media/livekit_publish.cpp) |
| Backup H.264 | AV1 advertises backup. H.264 publication создаётся по запросу; когда encoder не нужен, предусмотрено освобождение instances | [backup advertisement](../client/core/media/livekit_tracks.cpp#L189), [backup source](../client/core/media/livekit_publish.cpp), [release](../client/core/media/livekit_publish.cpp) |

Выбор слоя по размеру и видимости соответствует механизму [LiveKit adaptive stream](https://docs.livekit.io/transport/media/subscribe/#adaptive-stream). В этом клиенте он реализован своей политикой на C++, поэтому одних настроек SDK из документации недостаточно.

Для AV1 отправитель предлагает RTP-расширение Dependency Descriptor даже в режиме L1T1. Если стороны его согласовали, аппаратный энкодер указывает размер изображения на каждом ключевом кадре. Это позволяет FFmpeg заранее сменить контекст декодирования при переключении разрешения.

Если при декодировании AV1, H.264 или базового слоя HybridTile возникает ошибка конфигурации, [клиент зрителя](../client/core/media/video/codecs/decoder_recovery.cpp) один раз переоткрывает аппаратный декодер. Ключевой кадр он повторяет только до выдачи изображения. При ошибке зависимого кадра клиент запрашивает новый ключевой кадр и считает восстановление завершённым после успешной выдачи следующего зависимого кадра. При повторном сбое, потере устройства или тайм-ауте остаётся программный резерв WebRTC.

У зрителя получение и показ видео устроены следующим образом.

| Этап | Реальное поведение | Код |
|---|---|---|
| Remote track | Receiver сопоставляется с publication и participant, затем подключаются audio/video sinks | [on_track и bind](../client/core/media/livekit_client.cpp) |
| Receive codec | Если источник объявил AV1 и H.264, зритель может предпочесть H.264, когда аппаратно декодируется только он (`prefers_h264_receive`: H.264 есть, AV1 нет). Проверка идёт по GPU рендера: на Windows D3D11VA, на Linux VA-API или NVDEC, на macOS VideoToolbox (FFmpeg 7.1 из kit без AV1 VideoToolbox, поэтому зрители macOS почти всегда предпочитают H.264). Иначе используются обычные preferences, кроме явного runtime override | [receive preferences](../client/core/media/livekit_client.cpp), [prefers_h264_receive](../client/core/media/video/codecs/decoder_factory.cpp#L90) |
| Decoder factory | Всегда есть builtin software decoder. Если `decode_support()` для GPU рендера разрешает кодек, `create_decode_frames` выбирает бэкенд платформы, а `create_ffmpeg_decoder` собирает один FFmpeg-декодер над `FfmpegFrames`: D3D11VA (Windows), VA-API или CUDA/NVDEC (Linux, по вендору render node), VideoToolbox (macOS). Аппаратный decoder помещается в software fallback wrapper | [Create](../client/core/media/video/codecs/decoder_factory.cpp#L72), [create_ffmpeg_decoder](../client/core/media/video/codecs/ffmpeg_decoder.cpp#L370), [Linux](../client/core/media/video/gpu/linux/ffmpeg_frames.cpp#L540), [macOS](../client/core/media/video/gpu/macos/videotoolbox_frames.mm#L155) |
| GPU рендера | Главное окно сообщает идентификатор GPU, на котором рисует Qt: `VideoSinks::renderAdapter` даёт LUID адаптера на Windows (до отчёта используется DXGI adapter 0) и DRM render node на Linux (из EGL/GLX контекста; на macOS не нужен). `CallEngine::watchRenderAdapter` передаёт его ядру, `decode_support()` кэшируется по этому значению и проверяет аппаратные AV1/H.264 именно на этом GPU (D3D11VA, shared fences и shared NV12; VA-API или CUDA; VideoToolbox). От backend энкодера (NVENC, MF или другой) результат не зависит | [renderAdapter](../client/app/media/VideoFrames.cpp), [watchRenderAdapter](../client/app/calls/CallEngine.cpp#L161), [set_render_adapter](../client/core/media/video/codecs/hardware_encoding.cpp), [decode_support](../client/core/media/video/codecs/hardware_encoding.cpp), [D3D11](../client/core/media/video/gpu/windows/d3d11_shared_frames.cpp#L563), [Linux](../client/core/media/video/gpu/linux/ffmpeg_frames.cpp#L559), [macOS](../client/core/media/video/gpu/macos/videotoolbox_frames.mm#L160) |
| FFmpeg | `avcodec-61` и `avutil-59` из Qt kit загружаются во время выполнения (LoadLibraryEx из каталога приложения на Windows, dlopen на Linux и macOS), мажорные версии сверяются с заголовками. Тот же загрузчик использует VAAPI энкодер | [load_ffmpeg_api](../client/core/media/video/codecs/ffmpeg_api.cpp#L53) |
| Decode | Контекст `hw_device_ctx` создаётся устройством бэкенда (`FfmpegFrames::device`); готовый `AVFrame` передаётся `FfmpegFrames::take`, который возвращает `GpuFrame` или ничего. Любая ошибка decode, 10-bit вывод или отсутствие hardware format переводит decoder на software fallback. Для D3D11 H.264 пул поверхностей фиксируется (refs + запас) | [hw_device_ctx](../client/core/media/video/codecs/ffmpeg_decoder.cpp#L135), [take](../client/core/media/video/codecs/ffmpeg_decoder.cpp#L294), [FfmpegFrames](../client/core/media/video/codecs/ffmpeg_decoder.hpp#L17) |
| Windows: общие кадры | `D3d11SharedFrames::write` делает одну GPU-копию (`CopySubresourceRegion`) в слот кольца общих NV12-текстур (`kDecodedTextureRing`) и сигналит fence. Перед повторным использованием слота ждёт fence читателей. Полное кольцо роняет кадр и не останавливает decode | [write](../client/core/media/video/gpu/windows/d3d11_shared_frames.cpp#L389), [кольцо](../client/core/media/media_config.hpp#L60), [create_decode_frames](../client/core/media/video/gpu/windows/d3d11_shared_frames.cpp#L556) |
| Frame view | `GpuFrameBuffer` (native `VideoFrameBuffer` с `GpuFrame`) доходит до `DecodedVideoSink`, который отдаёт `GpuVideoFrameView` без чтения пикселей. `GpuFrame` несёт тег `GpuFrameBackend` (`D3d11`, `Vaapi`, `Cuda`, `VideoToolbox`, `ReadBackOnly`) и виртуальный `read_back`. NV12 от других декодеров сохраняется без конвертации в I420, остальные форматы приводятся к I420; buffer удерживается через `keep_alive` | [GpuFrame](../client/core/media/types.hpp#L131), [GpuFrameBuffer](../client/core/media/video/sinks.cpp#L53), [DecodedVideoSink](../client/core/media/video/sinks.cpp#L95) |
| Доставка в приложение | Frame (`VideoFrameView`: CPU, BGRA или GPU) проходит Session → CallEngine → VideoSinks | [session callback](../client/core/call/session/session.cpp), [CallEngine callback](../client/app/calls/CallEngine.cpp#L92) |
| Qt buffer (GPU) | `GpuVideoBuffer` наследует `QHwVideoBuffer` (`RhiTextureHandle`). `mapTextures` выполняется на render thread окна: берётся `GpuFrameReader` данного QRhi (один на RHI; создаётся из D3D11-устройства, EGL display с `gl_proc` или Metal device/queue) и вызывается `read`. VideoOutput сэмплирует NV12 без CPU-копий. Без reader (software scene graph, X11/GLX, другой GPU, неудачный импорт) и в `map()` кадр читается в CPU через `read_back` | [GpuVideoBuffer](../client/app/media/VideoFrames.cpp), [mapTextures](../client/app/media/VideoFrames.cpp), [readerFor](../client/app/media/VideoFrames.cpp), [GpuFrameReader](../client/core/media/video/gpu/frame_reader.hpp#L22) |
| Qt buffer (CPU) | `QVideoFrame` оборачивает CPU planes. Если `keep_alive` уже есть, дополнительной копии в wrapper нет | [DecodedVideoBuffer::map](../client/app/media/VideoFrames.cpp), [wrap](../client/app/media/VideoFrames.cpp) |
| Reader D3D11 | `D3d11` reader открывает общую текстуру на D3D11-устройстве окна, ждёт fence декодера; `GpuFrameRead` при разрушении вызывает `end_read` со своим fence | [read](../client/core/media/video/gpu/windows/d3d11_shared_frames.cpp#L687) |
| Linux VA-API | FFmpeg VA-API на DRM render node GPU рендера. Поверхность экспортируется как DMA-BUF (`av_hwframe_map` в `AV_PIX_FMT_DRM_PRIME`) и держится как lease на surface. Reader импортирует оба слоя через EGL (`eglCreateImageKHR`, `glEGLImageTargetTexture2DOES`) без копий, кэширует `EGLImage` и текстуры на surface и перед возвратом surface ставит GL fence. Сбой экспорта или импорта оставляет кадр на `read_back` | [VaapiFrame](../client/core/media/video/gpu/linux/ffmpeg_frames.cpp#L346), [export](../client/core/media/video/gpu/linux/ffmpeg_frames.cpp#L262), [read_dma_buf](../client/core/media/video/gpu/linux/gl_frame_reader.cpp#L494), [fence](../client/core/media/video/gpu/linux/gl_frame_reader.cpp#L398) |
| Linux NVDEC (FFmpeg) | CUDA-кадр. Reader регистрирует GL-текстуры в CUDA (`cuGraphicsGLRegisterImage`) и на потоке рендера делает одну копию CUDA → GL (`cuMemcpy2DAsync`) в слот пары; это единственная копия декодированного кадра на Linux. Без CUDA-GL interop кадр читается в CPU | [CudaFrame](../client/core/media/video/gpu/linux/ffmpeg_frames.cpp#L396), [read_cuda](../client/core/media/video/gpu/linux/gl_frame_reader.cpp#L554), [копия](../client/core/media/video/gpu/linux/gl_frame_reader.cpp#L649) |
| Linux X11/GLX | Если Qt рисует через GLX, EGL display отсутствует: render node определяется по GLX (`glx_render_node`), а импорт DMA-BUF недоступен, поэтому кадры читаются в CPU (`read_back`) | [glx_render_node](../client/core/media/video/gpu/linux/gl_frame_reader.cpp#L278), [create](../client/core/media/video/gpu/linux/gl_frame_reader.cpp#L698) |
| macOS VideoToolbox | FFmpeg VideoToolbox отдаёт `CVPixelBuffer`, который держит `VtFrame`. Reader через `CVMetalTextureCache` создаёт Metal-текстуры плоскостей без копий; кадр держится до завершения GPU. FFmpeg 7.1 в kit не имеет AV1 VideoToolbox, поэтому `decode_support` даёт только H.264 | [VtFrame](../client/core/media/video/gpu/macos/videotoolbox_frames.mm#L24), [MetalRead](../client/core/media/video/gpu/macos/videotoolbox_frames.mm#L225), [текстуры](../client/core/media/video/gpu/macos/videotoolbox_frames.mm#L267), [support](../client/core/media/video/gpu/macos/videotoolbox_frames.mm#L160) |
| Показ | `QVideoSink::setVideoFrame` получает frame; QML показывает его через VideoOutput | [VideoSinks::show](../client/app/media/VideoSinks.cpp), [MediaTile VideoOutput](../client/qml/calls/MediaTile.qml#L142) |

Аппаратный декодер выбирается независимо от того, какой энкодер включён: решают только значение `software`, при котором аппаратный decode выключен, и возможности GPU рендера. Поэтому установка любого GPU с D3D11VA (Windows), VA-API или NVDEC (Linux) либо VideoToolbox (macOS) при настройке по умолчанию (`auto`) даёт аппаратный decode. Подробности: [decode_support](../client/core/media/video/codecs/hardware_encoding.cpp), [default encoder](../client/core/media/runtime.hpp#L49).

Jitter buffer, сборка пакетов и момент запуска decode принадлежат libwebrtc. В просмотренной RTC configuration приложение не задаёт собственный численный jitter target. RTT candidate pair измеряет путь до SFU, а не задержку захват → экран зрителя.

Звук стрима и голос используют отдельные tracks.

```mermaid
flowchart TD
    SYS["Системный звук: WASAPI / PulseAudio / ScreenCaptureKit"] --> FRAMER["Capture thread: float PCM → SystemAudioFramer (Windows, macOS) или mixer (Linux) → int16 stereo, 48 kHz, 10 ms"]
    FRAMER --> SUBMIT["WebRtcRuntime::submit_system_audio_10ms"]
    SUBMIT --> STRACK["AudioTrackSource runtime, синхронно → screen audio Opus 128 кбит/с"]
    MIC["Микрофон → platform ADM → APM, RNNoise один раз на кадр и gate"] --> MTRACK["MicrophoneRouter → AudioTrackSource, синхронно → Opus 64 кбит/с"]
    STRACK --> SEND["WebRTC RTP/SRTP → LiveKit SFU"]
    MTRACK --> SEND
    SEND --> RECEIVE["WebRTC receive → NetEq: jitter, Opus decode, PLC → PCM"]
    RECEIVE --> PLAY["WebRTC mixing / volume / playout → platform ADM → устройство"]
    RECEIVE --> TAP["Decoded PCM sink: анализ активности голоса"]
```

[ScreenSharing](../client/core/media/video/screen/sharing.cpp) запускает захват через [sysaudio](https://github.com/Drist-Inc/sysaudio). Библиотека передаёт стереокадры int16 по 480 отсчётов на канал при 48 кГц. Поток захвата вызывает [submit_system_audio_10ms](../client/core/media/runtime.cpp), а источник WebRTC синхронно передаёт кадры получателям.

На Windows WASAPI исключает дерево собственного процесса. Если process loopback недоступен, передача звука не начинается. На Linux микшер PulseAudio накапливает 20 мс перед воспроизведением и хранит до 200 мс на источник. На macOS используются ScreenCaptureKit и CoreAudio Process Taps. Версия библиотеки закреплена в [Sysaudio.cmake](../cmake/deps/Sysaudio.cmake).

Микрофон проходит WebRTC APM и postprocessing (RNNoise на многоканальном кадре выполняется один раз: после downmix в моно, результат копируется в остальные каналы), затем маршрутизируется в отдельный track: [runtime.cpp](../client/core/media/runtime.cpp#L388), [MicrophoneRouter](../client/core/media/audio/track_source.cpp#L11), [denoise](../client/core/media/audio/microphone/processor.cpp#L109). У зрителя аудио воспроизводит WebRTC через platform ADM. Микшер уведомлений и tap активности голоса на потоке playout стали дешевле; PCM sink используется для активности голоса; Qt VideoOutput не воспроизводит этот звук: [playback/sinks.cpp](../client/core/media/audio/playback/sinks.cpp#L14), [notification_mixer.cpp](../client/core/media/audio/playback/notification_mixer.cpp#L18), [session audio callback](../client/core/call/session/session.cpp). Volume и enable/mute настраиваются в [playback/sinks.cpp](../client/core/media/audio/playback/sinks.cpp#L48).

Предлагаемые оптимизации ниже отсортированы по ожидаемой пользе и объёму изменения; реализованное (в том числе аппаратный decode и показ без копий на Linux и macOS, см. список ниже) в таблицу не входит. P0 означает первый этап, P1 следующий этап, P2 работу после измерений. Эффекты следует подтвердить на целевых устройствах.

| Приоритет | Для кого | Изменение и точка кода | Ожидаемый эффект | Стоимость и основной риск |
|---|---|---|---|---|
| P0 | Стримящий и зритель | Сделать `Adaptive` обычным режимом, сохранить Static как явную настройку. Убрать высокие обязательные minima из стандартного профиля: [default](../client/core/media/enums.hpp#L24), [min=max](../client/core/media/livekit_tracks.cpp#L82) | Меньше требований к upload, меньше причин для перегрузки канала и сетевых пауз | Низкая/средняя. Качество может снижаться при нехватке полосы; проверить сохранённые настройки и поведение текста |
| P0 | Зритель и стримящий | Для grid/thumbnail использовать размер плитки × DPR. Полное качество запрашивать при focus/fullscreen/zoom: [MediaTile.qml](../client/qml/calls/MediaTile.qml#L559) | Меньше receive traffic, decode и upload пикселей. Dynacast чаще сможет выключать высокие слои у стримящего | Низкая. При раскрытии плитки понадобится быстро вернуть качество; проверить мелкий текст |
| P1 | Стримящий | Разделить профили текста и движения. Для текста сохранять разрешение и снижать FPS; для игры сохранять FPS. Bitrate учитывать вместе с FPS и кодеком: [cap formula](../client/core/media/livekit_tracks.cpp#L16), [MAINTAIN_FRAMERATE](../client/core/media/livekit_publish.cpp) | Улучшение читаемости текста при ограниченной сети; более подходящий budget для 15 и 240 FPS | Средняя. Нужны сравнения text sharpness, motion и frame drops |
| P1 | Стримящий и зритель | Пересмотреть лестницу 2K/4K: добавить доступный низкий слой и ограничить FPS нижних слоёв независимо от верхнего: [profile](../client/core/media/livekit_tracks.cpp), [max_framerate](../client/core/media/livekit_tracks.cpp#L93) | Сейчас нижний слой 4K уже 1080p. Более низкий слой поможет слабой сети и маленьким плиткам | Средняя. Дополнительные encoders расходуют GPU/CPU; лестницу нужно выбирать по спросу. SVC потребует отдельной проверки SFU и codecs |
| P1 | Стримящий | Для VAAPI обновлять rates без `Release/open`, где драйвер позволяет (VideoToolbox уже меняет битрейт, `DataRateLimits` и FPS на живой сессии: [set_rates](../client/core/media/video/codecs/macos/videotoolbox_encoder.cpp#L232)); остальные изменения объединять: [set_rates](../client/core/media/video/codecs/linux/vaapi_encoder.cpp#L55) | Меньше остановок и дополнительных keyframes при адаптации bitrate/FPS | Средняя. Backend APIs и драйверы по-разному поддерживают reconfigure |
| P2 | Стримящий Linux Intel/AMD | Native capture-to-encode для VA-API (F2): тот же DMA-BUF потребитель, `av_hwframe_map` DRM_PRIME → VAAPI и VPP в поверхность VADisplay энкодера. Сейчас Wayland с VAAPI идёт через CPU BGRA → I420: [Linux capture](../client/core/media/video/screen/linux/capture.cpp#L195), [VAAPI](../client/core/media/video/codecs/linux/vaapi_encoder.cpp#L160) | Удаление CPU-пути на Intel/AMD | Высокая; нет Linux Intel/AMD машины для проверки |

`QHwVideoBuffer` относится к приватному API Qt: при каждом обновлении Qt проверять [Qt QAbstractVideoBuffer](https://doc.qt.io/qt-6/qabstractvideobuffer.html) и [QVideoFrame](https://doc.qt.io/qt-6/qvideoframe.html). Для Linux NVIDIA остаётся одна копия CUDA → GL на потоке рендера; убрать её можно только общим буфером CUDA/GL, и это стоит проверять после профилирования.

Для startup budget стоит отказаться от безусловных 24 Мбит/с при открытии PC и выбирать начальное значение по активному профилю: [open_pc](../client/core/media/livekit_client.cpp).

VideoToolbox кодирует асинхронно: в кодировщике одновременно до `kVideoToolboxFramesInFlight` кадров, результат приходит из колбэка VideoToolbox, и [`AsyncFrames`](../client/core/media/video/codecs/hardware_encoder.cpp#L58) сопоставляет его с метаданными своего кадра по RTP timestamp. Раньше каждый кадр ждал `CompleteFrames`, и на M2 Pro бенчмарк показал потолок 28 к/с на 4K и 50 к/с на 1440p ([encode](../client/core/media/video/codecs/macos/videotoolbox_encoder.cpp#L440)). Сессия сначала открывается с `EnableLowLatencyRateControl`, при отказе без него, и с `PrioritizeEncodingSpeedOverQuality`. NVENC остаётся синхронным: на RTX 4080 SUPER кадр 4K кодируется за 4,7 мс.

Уже реализовано, и повторно считать отсутствующим это не следует:

- Режим `auto` по умолчанию: лучший аппаратный энкодер, GPU capture и аппаратный decode; сохранённый выбор, включая `software`, не меняется.
- Windows GPU capture/scale/encode без CPU-копий: кадр WGC кодируется из поверхности захвата (копирование в слот только как fallback), один общий NV12 на кадр для NVENC и MF, кэш views видеопроцессора, один readback на кадр для software-энкодеров и H.264 backup, пул I420 для OpenH264.
- CPU-путь экрана: раздельные пулы conversion и adaptation, масштабирование BGRA до пресета перед единственным BGRA → I420, XDamage (X11) и WGC zero-hertz: статичный экран не преобразуется заново; буферы preview переиспользуются.
- Выбор аппаратного декодера независимо от энкодера, по GPU рендера Qt (`VideoSinks::renderAdapter` → `CallEngine::watchRenderAdapter` → `decode_support`), и показ без CPU-копий через один `GpuFrameReader` на QRhi и `QHwVideoBuffer::mapTextures`: Windows FFmpeg D3D11VA → общий NV12 ring с D3D11 fences; Linux VA-API → DMA-BUF → EGLImage с GL fence (без копий; X11/GLX читает в CPU), Linux NVDEC через FFmpeg с одной копией CUDA → GL; macOS VideoToolbox → `CVMetalTextureCache` без копий (AV1 там нет, зрители предпочитают H.264).
- Захват экрана на GPU (этап F): Wayland + NVENC - DMA-BUF из PipeWire → EGL/GL NV12 → CUDA-слот → NVENC без CPU; macOS + VideoToolbox - свой ScreenCaptureKit `420v` → VideoToolbox без копий; локальный preview - тот же GPU-кадр. Пул буферов VP8 simulcast в форке WebRTC убирает выделения памяти на слоях камеры.
- На Windows локальный предпросмотр с совпадающими адаптерами захвата и рендера остаётся на GPU и при одновременном запросе миниатюры.
- Камера: MJPEG декодируется libyuv `MJPGToI420` прямо в пулированный I420 без `QImage`; NV12 остаётся NV12 до VP8. Запасной путь `read_bgra` на Windows использует BT.709.
- Compressed output MF и VideoToolbox копируется один раз; VAAPI конвертирует прямо в отображённую поверхность.
- Выключение невидимого video, объединение views, dynacast, освобождение ненужных encoders, software fallback и передача CPU frames в Qt без копии при `keep_alive`.
- Аудио: RNNoise один раз на кадр; `AudioTrackSource` доставляет кадры синхронно без перехода на worker; системный звук идёт с потока захвата через свой framer прямо в `submit_system_audio_10ms`; микшер уведомлений и tap речи дешевле на потоке playout.

`supports_native_handle=false` у NVENC само по себе не доказывает readback: native `Scale/CropAndScale` сохраняет GPU view. Изменять этот флаг без проверки размеров каждого simulcast слоя нельзя: [EncoderInfo](../client/core/media/video/codecs/hardware_encoder.cpp#L383), [native CropAndScale](../client/core/media/video/gpu/windows/d3d11_frame_buffer.cpp#L646).

Проверку изменений следует привязать к этапам pipeline, чтобы отличать encode overload от сетевой паузы и задержки показа.

| Этап | Что измерять | Что уже есть |
|---|---|---|
| Стримящий | Source FPS, encode FPS, encode time, encoder implementation, активные RIDs/кодеки, сумма bitrate всех слоёв | [outbound stats](../client/core/media/stats.hpp#L96), [screen stats](../client/core/media/video/screen/stats.cpp#L305) |
| Сеть | Available outgoing bitrate, selected ICE pair, UDP/TCP/relay, RTT, loss, NACK/PLI, route changes | [stats parser](../client/core/media/stats_parse.cpp#L165). Сейчас выбирается первый nominated pair; selected route и тип транспорта стоит добавить |
| Зритель | Decode FPS/time, jitter target/actual, drops, freeze count, decoder implementation | [inbound stats](../client/core/media/stats.hpp#L48), [decode metrics](../client/core/media/video/screen/stats.cpp#L142) |
| Память и GPU | Для всех аппаратных декодеров (D3D11VA, VA-API, CUDA, VideoToolbox) в логе decoder: пик занятых surface/слотов (`leased_peak`) и число уроненных кадров; capture conversion и encoder waits | [leased_peak](../client/core/media/video/codecs/ffmpeg_decoder.cpp#L336), [take_leased_peak](../client/core/media/video/codecs/ffmpeg_decoder.hpp#L24) |
| Показ | Возраст кадра, decode-to-sink и sink-to-actual-present, render FPS и frame drops | Новые измерения у [VideoSinks::show](../client/app/media/VideoSinks.cpp) и renderer; decode FPS не равен render FPS |
| Старт и смена качества | Join → ICE → первый decoded/rendered frame; время переключения слоя и восстановления после паузы | Точки [joined](../client/core/media/livekit_client.cpp), [on_track](../client/core/media/livekit_client.cpp), [VideoSinks](../client/app/media/VideoSinks.cpp) |

Сбор статистики можно объединить: CallPulse запрашивает её каждые 2 секунды, а отдельный LiveKit logger снова собирает данные каждые 10 секунд. Один snapshot можно передавать UI, tracker и logger: [CallPulse wiring](../client/core/call/controller.cpp#L405), [2-second interval](../shared/config.hpp#L66), [LiveKit stats tick](../client/core/media/livekit_client.cpp), [10-second interval](../client/core/media/media_config.hpp#L82).

Для сравнения нужны одинаковые capture source, сцена, FPS, resolution, codec, число зрителей и сеть. Полезны сценарии: текст IDE, динамичное видео/игра, маленькая плитка, fullscreen, несколько streams, AV1 и H.264 зрители одновременно, ограниченный upload, смена разрешения и скрытие окна. Считать rolling p50/p95, суммарный трафик, CPU/GPU, freeze и читаемость текста. Для сквозной задержки использовать frame marker и согласованный способ измерения времени; RTT до SFU её не заменяет.

В репозитории уже есть проверки, на которые можно опереться.

| Сценарий | Код теста |
|---|---|
| AV1 и H.264 на одном track, выключение ненужного backup | [test_livekit_media.cpp](../client/tests/core/integration/test_livekit_media.cpp#L869) |
| 4K источник и разные разрешения мониторов зрителей | [test_livekit_media.cpp](../client/tests/core/integration/test_livekit_media.cpp#L1502) |
| Публикация и decode выше 60 FPS | [test_livekit_media.cpp](../client/tests/core/integration/test_livekit_media.cpp#L1608) |
| Непрерывность и качество decoded media | [test_livekit_media.cpp](../client/tests/core/integration/test_livekit_media.cpp#L1913) |
| Native AV1/H.264 encode и сохранение shared captured frames | [test_nvenc_gpu.cpp](../client/tests/core/integration/test_nvenc_gpu.cpp#L561) |
| FFmpeg decoder через fake-таблицу FFmpeg (все платформы, 4 бэкенда с fakes: D3D11, VA-API, CUDA, VideoToolbox): GPU-кадр, software fallback, полный ring, пул ссылок | [test_ffmpeg_decoder.cpp](../client/tests/core/unit/test_ffmpeg_decoder.cpp#L233) |
| Импорт DMA-BUF и GL reader с fakes (Linux): атрибуты EGLImage, выбор бэкенда по render node, lease и GL fence, повторное использование текстур | [test_gl_frame_import.cpp](../client/tests/core/unit/test_gl_frame_import.cpp#L557) |
| VA-API и NVDEC на реальном GPU (Linux, метка gpu): пиксели, lease, GL reader сэмплирует то же, что `read_back`, два контекста на двух потоках | [test_ffmpeg_gpu_linux.cpp](../client/tests/core/integration/test_ffmpeg_gpu_linux.cpp#L251) |
| VideoToolbox на реальном GPU (macOS, метка gpu): пиксели и цвет без копий, удержание кадров, Metal reader | [test_videotoolbox_gpu.mm](../client/tests/core/integration/test_videotoolbox_gpu.mm#L89) |
| D3D11VA на реальном GPU (Windows, метка gpu): пиксели без readback, второе устройство, полный ring, кадры переживают decoder; `D3d11PreviewGpu` - локальный preview рисуется в общий слот и сэмплируется рендерером | [test_d3d11va_gpu.cpp](../client/tests/core/integration/test_d3d11va_gpu.cpp#L131), [D3d11PreviewGpu](../client/tests/core/integration/test_d3d11va_gpu.cpp#L290) |
| CUDA-слоты с fake CUDA (Linux): выдача и освобождение слотов, флаги primary-контекста, readback NV12/I420, crop/scale, `gpu_view` | [test_cuda_frames.cpp](../client/tests/core/unit/test_cuda_frames.cpp) |
| DMA-BUF потребитель с fake-конвертером (Linux): новейший кадр, отказ, disable, целевой размер, гонка потоков | [test_pipewire_gpu_capture.cpp](../client/tests/core/unit/test_pipewire_gpu_capture.cpp) |
| DMA-BUF → CUDA NV12 на реальном GPU (Linux NVIDIA, метка gpu): цветные полосы BT.709 ±2 из linear и modifier BO, crop, box 4K→1080p, `gpu_view` | [test_screen_gpu_linux.cpp](../client/tests/core/integration/test_screen_gpu_linux.cpp) |
| `CvPixelFrameBuffer` (macOS): NV12 без копий, ToI420, crop/scale; VideoToolbox native encode из 420v (метка gpu) | [test_cv_pixel_frame_mac.cpp](../client/tests/core/unit/test_cv_pixel_frame_mac.cpp), [test_videotoolbox_gpu.mm](../client/tests/core/integration/test_videotoolbox_gpu.mm) |
| Длительная передача publisher → subscribers | [test_livekit_soak.cpp](../client/tests/core/integration/test_livekit_soak.cpp#L674) |

Первыми стоит проверить Adaptive и viewport по размеру плитки. Затем сравнить rate reconfiguration (VAAPI, VideoToolbox) и профили текста и движения; native capture-to-encode на Linux и macOS (этап F) требует benchmark на железе владельца, VA-API энкод для Intel/AMD (F2) - отдельной реализации и benchmark и проверки lifetime, поскольку выигрыш зависит от GPU, сцены и числа streams. SVC и asynchronous encode также нужно измерять отдельно.

После отказа аппаратного кодировщика активная трансляция повторяет попытку GPU через 30 секунд при следующем сборе статистики. Пересоздаётся send stream WebRTC с прежними track и codec. Пока прежняя операция драйвера не вернулась, повтор запрещён; явный выбор software не меняется.
