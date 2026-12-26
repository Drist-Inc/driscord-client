"""Exercise an extracted AppImage's Qt OpenGL frame and CEF renderer."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("appimage", type=Path)
    parser.add_argument("--headless", action="store_true", help="start Weston with software EGL")
    parser.add_argument("--platform", choices=("wayland", "xcb"), default="wayland")
    parser.add_argument("--mounted", action="store_true", help="also test FUSE mounting (requires /dev/fuse)")
    args = parser.parse_args()
    if args.headless and args.platform != "wayland":
        parser.error("--headless requires --platform wayland")
    appimage = args.appimage.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="driscord-package-smoke-") as directory:
        root = Path(directory)
        env = dict(os.environ, QT_QPA_PLATFORM=args.platform, QSG_RHI_BACKEND="opengl",
                   QSG_INFO="1", LD_DEBUG="libs", DRISCORD_CEF_TEST_NO_SANDBOX="1",
                   XDG_CONFIG_HOME=str(root / "config"), XDG_CACHE_HOME=str(root / "cache"),
                   XDG_DATA_HOME=str(root / "data"))
        # Ambient overrides must not turn an OpenGL smoke into a software scene graph test.
        for key in ("QT_QUICK_BACKEND", "QMLSCENE_DEVICE", "LD_PRELOAD", "APPIMAGE_EXTRACT_AND_RUN", "APPIMAGE"):
            env.pop(key, None)
        compositor = None
        with (root / "weston.log").open("w+") as log:
            try:
                if args.headless:
                    runtime = root / "runtime"
                    runtime.mkdir(mode=0o700)
                    env.update(XDG_RUNTIME_DIR=str(runtime), WAYLAND_DISPLAY="driscord-smoke",
                               LIBGL_ALWAYS_SOFTWARE="1")
                    compositor = subprocess.Popen(
                        ["weston", "--backend=headless-backend.so", "--use-gl", "--no-config",
                         "--socket=driscord-smoke", "--idle-time=0"],
                        env=env, stdout=log, stderr=subprocess.STDOUT)
                    deadline = time.monotonic() + 15
                    while not (runtime / "driscord-smoke").exists():
                        if compositor.poll() is not None or time.monotonic() > deadline:
                            raise RuntimeError("Weston failed to start")
                        time.sleep(.1)
                subprocess.run([str(appimage), "--appimage-extract"], cwd=root,
                               check=True, stdout=subprocess.DEVNULL, timeout=120)
                launchers = [root / "squashfs-root/AppRun"]
                if args.mounted:
                    launchers.append(appimage)
                for launcher in launchers:
                    result = subprocess.run(
                        [str(launcher), "--smoke-test", "--api-url", "http://127.0.0.1:9003",
                         "--profile", "package-smoke"], env=env, text=True,
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=90)
                    output = result.stdout
                    if result.returncode or "[graphics] OpenGL unavailable" in output or \
                            "[smoke] Qt Quick frame rendered" not in output or \
                            "[cef-activities] renderer JavaScript verified" not in output:
                        print(output)
                        raise RuntimeError(f"Packaged renderer smoke failed: {launcher}")
                    loaded = {Path(line.split("calling init:", 1)[1].strip())
                              for line in output.splitlines() if "calling init:" in line}
                    bundled_host_gfx = [
                        path for path in loaded
                        if re.fullmatch(r"lib(?:va(?:-(?:drm|x11|wayland|glx))?|vulkan)\.so.*", path.name)
                        and (root / "squashfs-root" in path.parents or
                             any(parent.name.startswith(".mount_") for parent in path.parents))
                    ]
                    if bundled_host_gfx:
                        raise RuntimeError(
                            f"Loader unexpectedly loaded bundled host graphics libraries {bundled_host_gfx}: {launcher}")
                    if args.platform == "wayland":
                        wayland = [line.strip() for line in output.splitlines()
                                   if "calling init:" in line and "libwayland-client.so" in line]
                        if not wayland or any("squashfs-root" in line or "/.mount_" in line for line in wayland):
                            print(output)
                            raise RuntimeError("Loader did not confirm host libwayland-client")
                        print("\n".join(wayland))
                    print(f"PASS: {launcher.name}: Qt OpenGL frame and CEF renderer ({args.platform})")
            except Exception as error:
                if isinstance(error, subprocess.TimeoutExpired) and error.output:
                    print(error.output.decode(errors="replace") if isinstance(error.output, bytes) else error.output)
                log.seek(0)
                print(log.read())
                raise
            finally:
                if compositor is not None:
                    compositor.terminate()
                    try:
                        compositor.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        compositor.kill()
                        compositor.wait()


if __name__ == "__main__":
    main()
