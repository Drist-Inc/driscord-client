#!/usr/bin/env python3
"""Install the Linux Android build tools into an ignored cache and print their environment.

The tools stay in DRISCORD_ANDROID_CACHE (default .cache/android). CI has no
direct internet: with CI_FETCH_URL set, every download goes through the
dependency cache, including those of sdkmanager and Gradle.
"""
import fcntl
import hashlib
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import xml.etree.ElementTree as ET
import zipfile

ROOT = Path(__file__).resolve().parent.parent
CACHE = Path(os.environ.get("DRISCORD_ANDROID_CACHE", ROOT / ".cache/android")).resolve()
MIRROR = os.environ.get("CI_FETCH_URL", "").rstrip("/")
NDK_VERSION = "27.2.12479018"
SDK_PACKAGES = ("platform-tools", "platforms;android-36", "build-tools;36.0.0",
                f"ndk;{NDK_VERSION}")
GRADLE_MIRROR_INIT = '''def mirror = { RepositoryHandler repositories ->
    repositories.withType(MavenArtifactRepository).configureEach { repository ->
        def url = repository.url.toString()
        if (url.startsWith('https://')) {
            repository.url = uri('@MIRROR@/' + url.substring(8))
            repository.allowInsecureProtocol = true
        }
    }
}
beforeSettings { settings ->
    mirror(settings.pluginManagement.repositories)
    mirror(settings.buildscript.repositories)
}
allprojects {
    mirror(buildscript.repositories)
    mirror(repositories)
}
'''


def fetched(url):
    return url.replace("https://", MIRROR + "/", 1) if MIRROR else url


def download(url, path, algorithm, expected):
    print(f"Downloading {path.name}", file=sys.stderr, flush=True)
    with urllib.request.urlopen(fetched(url), timeout=120) as source, path.open("wb") as target:
        shutil.copyfileobj(source, target)
    digest = hashlib.new(algorithm)
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    if digest.hexdigest() != expected:
        raise RuntimeError(f"Checksum mismatch for {path}")


def prepare_java():
    jdk = CACHE / "jdk"
    if not (jdk / "bin/java").is_file():
        url = ("https://download.java.net/java/GA/jdk21.0.2/"
               "f2283984656d49d69e91c558476027ac/13/GPL/"
               "openjdk-21.0.2_linux-x64_bin.tar.gz")
        with urllib.request.urlopen(fetched(url + ".sha256"), timeout=120) as response:
            checksum = response.read().decode().split()[0]
        archive = CACHE / "jdk.tar.gz"
        download(url, archive, "sha256", checksum)
        staging = CACHE / "jdk-unpack"
        staging.mkdir(exist_ok=True)
        with tarfile.open(archive) as packed:
            packed.extractall(staging, filter="data")
        entries = list(staging.iterdir())
        if len(entries) != 1 or not (entries[0] / "bin/java").is_file():
            raise RuntimeError("Unexpected JDK archive layout")
        # Copying also works on Windows-mounted WSL workspaces whose ACLs
        # can reject renaming an extracted directory of executable files.
        shutil.copytree(entries[0], jdk, dirs_exist_ok=True)
        shutil.rmtree(staging)
        archive.unlink()
    return jdk


def prepare_sdk(java):
    sdk = CACHE / "sdk"
    tools = sdk / "cmdline-tools/19.0"
    if not (tools / "bin/sdkmanager").is_file():
        with urllib.request.urlopen(
                fetched("https://dl.google.com/android/repository/repository2-1.xml"), timeout=120) as response:
            repository = ET.parse(response).getroot()
        package = next(p for p in repository.findall("remotePackage")
                       if p.get("path") == "cmdline-tools;19.0")
        archive_info = next(a for a in package.findall("archives/archive")
                            if a.findtext("host-os") == "linux").find("complete")
        filename = archive_info.findtext("url")
        archive = CACHE / "cmdline-tools.zip"
        download("https://dl.google.com/android/repository/" + filename, archive,
                 "sha1", archive_info.findtext("checksum"))
        staging = CACHE / "cmdline-unpack"
        with zipfile.ZipFile(archive) as packed:
            packed.extractall(staging)
        tools.parent.mkdir(parents=True, exist_ok=True)
        shutil.copytree(staging / "cmdline-tools", tools, dirs_exist_ok=True)
        shutil.rmtree(staging)
        for executable in (tools / "bin").iterdir():
            executable.chmod(executable.stat().st_mode | 0o111)
        archive.unlink()
    env = dict(os.environ, JAVA_HOME=str(java), ANDROID_SDK_ROOT=str(sdk))
    if MIRROR:
        env["SDK_TEST_BASE_URL"] = fetched("https://dl.google.com/android/repository/")
    manager = [str(tools / "bin/sdkmanager"), f"--sdk_root={sdk}"]
    subprocess.run(manager + ["--licenses"], input="y\n" * 100, text=True, env=env,
                   stdout=sys.stderr, check=True)
    subprocess.run(manager + list(SDK_PACKAGES), env=env, stdout=sys.stderr, check=True)
    return sdk


def prepare_qt(java, sdk, openssl):
    env = dict(
        os.environ,
        JAVA_HOME=str(java),
        ANDROID_SDK_ROOT=str(sdk),
        ANDROID_NDK_ROOT=str(sdk / "ndk" / NDK_VERSION),
        DRISCORD_ANDROID_OPENSSL_ROOT=str(openssl),
    )
    with tempfile.TemporaryDirectory(prefix="driscord-qt-env-") as tmp:
        env_file = Path(tmp) / "qt.env"
        subprocess.run(
            [
                "cmake",
                "-DDRISCORD_QT_TARGET=android",
                f"-DDRISCORD_QT_ENV_FILE={env_file}",
                "-P",
                str(ROOT / "cmake/deps/QtFetch.cmake"),
            ],
            env=env,
            stdout=sys.stderr,
            check=True,
        )
        resolved = {}
        for line in env_file.read_text(encoding="utf-8").splitlines():
            if "=" in line:
                key, value = line.split("=", 1)
                resolved[key.strip()] = value.strip()
    if "QT_HOST_PATH" not in resolved or "DRISCORD_QT_ANDROID_ROOT" not in resolved:
        raise RuntimeError(f"QtFetch.cmake did not output expected Android Qt paths: {resolved}")
    return Path(resolved["QT_HOST_PATH"]), Path(resolved["DRISCORD_QT_ANDROID_ROOT"])


def prepare_protoc():
    project = CACHE / "protoc-project"
    build = CACHE / "protoc-build"
    protoc = build / "_deps/protobuf-build/protoc"
    if not protoc.is_file():
        project.mkdir(exist_ok=True)
        (project / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.25)
project(driscord_host_protoc LANGUAGES C CXX)
include(FetchContent)
include("{ROOT}/cmake/DriscordHelpers.cmake")
set(protobuf_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(protobuf_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(protobuf_WITH_ZLIB OFF CACHE BOOL "" FORCE)
set(protobuf_INSTALL OFF CACHE BOOL "" FORCE)
driscord_fetch(protobuf 22fdaf641b31655d4b2297f9981fa5203b2866f8332d3c6333f6b0107bb320de
    https://github.com/protocolbuffers/protobuf/archive/refs/tags/v21.12.tar.gz)
FetchContent_MakeAvailable(protobuf)
''')
        subprocess.run(["cmake", "-S", str(project), "-B", str(build), "-G", "Ninja",
                        "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_POLICY_VERSION_MINIMUM=3.5",
                        "-DCMAKE_C_COMPILER_LAUNCHER=ccache", "-DCMAKE_CXX_COMPILER_LAUNCHER=ccache"],
                       stdout=sys.stderr, check=True)
        subprocess.run(["cmake", "--build", str(build), "--target", "protoc", "-j", "8"],
                       stdout=sys.stderr, check=True)
    if subprocess.check_output([str(protoc), "--version"], text=True).strip() != "libprotoc 3.21.12":
        raise RuntimeError("The host protoc must be 3.21.12")
    return protoc


def prepare_openssl(sdk):
    output = CACHE / "openssl/arm64-v8a"
    env = dict(os.environ, ANDROID_NDK_ROOT=str(sdk / "ndk" / NDK_VERSION),
               DRISCORD_ANDROID_OPENSSL_ROOT=str(output))
    env["PATH"] = str(Path(sys.executable).parent) + os.pathsep + os.environ["PATH"]
    subprocess.run(["bash", str(ROOT / "scripts/build_android_openssl.sh")], env=env,
                   stdout=sys.stderr, check=True)
    return output


def prepare_gradle(qt_android):
    home = CACHE / "gradle-home"
    if not MIRROR:
        return home
    properties = (qt_android / "src/3rdparty/gradle/gradle/wrapper/gradle-wrapper.properties").read_text()
    url = re.search(r"^distributionUrl=(.+)$", properties, re.M).group(1).strip().replace("\\:", ":")
    name = url.rsplit("/", 1)[1]
    number = int.from_bytes(hashlib.md5(url.encode()).digest(), "big")
    digits = ""
    while number:
        number, digit = divmod(number, 36)
        digits = "0123456789abcdefghijklmnopqrstuvwxyz"[digit] + digits
    distribution = home / "wrapper/dists" / name.removesuffix(".zip") / digits
    if not (distribution / (name + ".ok")).is_file():
        shutil.rmtree(distribution, ignore_errors=True)
        distribution.mkdir(parents=True)
        with urllib.request.urlopen(fetched(url + ".sha256"), timeout=120) as response:
            checksum = response.read().decode().split()[0]
        download(url, distribution / name, "sha256", checksum)
        subprocess.run(["cmake", "-E", "tar", "xf", name], cwd=distribution, stdout=sys.stderr, check=True)
        (distribution / (name + ".ok")).touch()
    init = home / "init.d/driscord-maven-mirror.gradle"
    init.parent.mkdir(parents=True, exist_ok=True)
    init.write_text(GRADLE_MIRROR_INIT.replace("@MIRROR@", MIRROR))
    return home


def main():
    if sys.platform != "linux" or sys.version_info < (3, 11):
        raise SystemExit("Android preparation requires Linux and Python 3.11 or newer (WSL is supported)")
    os.environ.update(CCACHE_BASEDIR=str(ROOT), CCACHE_NOHASHDIR="1")
    CACHE.mkdir(parents=True, exist_ok=True)
    with (CACHE / "prepare.lock").open("w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        java = prepare_java()
        sdk = prepare_sdk(java)
        openssl = prepare_openssl(sdk)
        host, android = prepare_qt(java, sdk, openssl)
        protoc = prepare_protoc()
        gradle = prepare_gradle(android)
    values = {"JAVA_HOME": java, "ANDROID_SDK_ROOT": sdk, "ANDROID_HOME": sdk,
              "ANDROID_NDK_ROOT": sdk / "ndk" / NDK_VERSION, "QT_HOST_PATH": host,
              "GRADLE_USER_HOME": gradle, "DRISCORD_ANDROID_CACHE": CACHE,
              "DRISCORD_QT_ANDROID_ROOT": android, "DRISCORD_WEBRTC_TARGET": "android",
              "DRISCORD_ANDROID_OPENSSL_ROOT": openssl,
              "DRISCORD_PROTOC": protoc}
    output = CACHE / "env.sh"
    python_bin = shlex.quote(str(Path(sys.executable).parent))
    output.write_text(f"export PATH={python_bin}:$PATH\n" +
                      "".join(f"export {key}={shlex.quote(str(value))}\n"
                              for key, value in values.items()))
    print(f"Android tools ready. source {output}", file=sys.stderr)
    for key, value in values.items():
        print(f"{key}={value}")


if __name__ == "__main__":
    main()
