include_guard(GLOBAL)

# CUPS needs Avahi and CEF loads both X extensions even on Wayland.
set(DRISCORD_CEF_BUNDLED_SONAMES
    libavahi-client.so.3 libavahi-common.so.3
    libXcomposite.so.1 libXdamage.so.1)

# Shared by runtime deployment and the staged ELF dependency gate.
set(DRISCORD_LINUX_SYSTEM_LIBRARIES
    ld-linux-x86-64.so.2 libc.so.6 libm.so.6 libdl.so.2 libpthread.so.0
    librt.so.1 libresolv.so.2 libatomic.so.1 libstdc++.so.6 libgcc_s.so.1
    libGL.so.1 libGLX.so.0 libEGL.so.1 libOpenGL.so.0 libdrm.so.2 libgbm.so.1
    libwayland-client.so.0 libwayland-cursor.so.0 libwayland-egl.so.1
    libX11.so.6 libX11-xcb.so.1 libXext.so.6 libXfixes.so.3 libXrandr.so.2
    libXtst.so.6
    libxcb.so.1 libxcb-glx.so.0 libxcb-dri3.so.0
    libfontconfig.so.1 libfreetype.so.6
    libglib-2.0.so.0 libgobject-2.0.so.0 libgio-2.0.so.0 libgthread-2.0.so.0
    libdbus-1.so.3 libpulse.so.0 libpulse-simple.so.0
    libz.so.1 libbz2.so.1
    libgssapi_krb5.so.2
    libnspr4.so libnss3.so libnssutil3.so libsmime3.so libexpat.so.1
    libudev.so.1 libasound.so.2)
