"""Build an offline installer from the published v1.5-beta ModernCore.zip."""
# ModernCore installer · xinitkey/ModernCore · CC BY-NC-SA 4.0
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import zipfile

SRC = Path(__file__).resolve().parent
ROOT = SRC.parent
OUT = ROOT / "build" / "installer"
ARCHIVE = "3a7d905936e2d9debc9e9a1c5f8e89b2647c1311e22561f6e4c4095f852c7e71"
PLUGIN = "75c7bf28b0d8771df27aa21e7afbc05b0ef7c24f63d07cf5bcc3a8da10d34b6e"
NAME = "ModernCore-v1.5-beta-Setup-"


def run(*args):
    subprocess.run(args, cwd=OUT, check=True)


def prepare(path):
    if hashlib.sha256(path.read_bytes()).hexdigest() != ARCHIVE:
        raise ValueError("Expected the original xinitkey/ModernCore v1.5-beta ModernCore.zip")
    with zipfile.ZipFile(path) as archive:
        data = archive.read("ModernCore(tg @softik_inquisitor).asi")
    if hashlib.sha256(data).hexdigest() != PLUGIN:
        raise ValueError("Incorrect ASI digest")
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / "payload.asi").write_bytes(data)
    shutil.copyfile(ROOT / "LICENSE", OUT / "LICENSE")


def windows():
    flags = ["cl", "/nologo", "/std:c++20", "/O2", "/W4", "/WX", "/utf-8",
             "/EHsc", "/MT", "/DUNICODE", "/D_UNICODE", "/D_WIN32_WINNT=0x0A00"]
    run(*flags, "/DMC_INSTALLER_TEST", SRC / "tests.cpp", "/Fe:tests.exe")
    run(OUT / "tests.exe", "payload.asi")
    run("rc", "/nologo", "/fo", "setup.res", SRC / "setup.rc")
    exe = OUT / (NAME + "Windows-x86.exe")
    run(*flags, SRC / "windows.cpp", "setup.res", "/Fe:" + exe.name, "/link",
        "/SUBSYSTEM:WINDOWS", "/MANIFEST:EMBED", "ole32.lib", "shell32.lib", "uuid.lib", "user32.lib")
    run("mt", "-nologo", "-inputresource:" + exe.name + ";#1", "-out:setup.manifest")
    if b"Microsoft.Windows.Common-Controls" not in (OUT / "setup.manifest").read_bytes():
        raise ValueError("Missing Common Controls v6 dependency")
    run(exe, "--verify")
    subprocess.run([exe, "--test-dialog"], cwd=OUT, check=True, timeout=20)
    print("PASS: embedded manifest and Windows task dialog")
    return exe


def mac():
    flags = ["clang++", "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror"]
    run(*flags, "-DMC_INSTALLER_TEST", SRC / "tests.cpp", "-o", "tests")
    run(OUT / "tests", "payload.asi")
    app = OUT / "ModernCore Setup.app"
    if app.exists():
        raise FileExistsError(f"Move the previous build first: {app}")
    contents = app / "Contents"
    binary = contents / "MacOS" / "ModernCoreSetup"
    resources = contents / "Resources"
    binary.parent.mkdir(parents=True)
    resources.mkdir()
    shutil.copyfile(SRC / "Info.plist", contents / "Info.plist")
    for item in ["LICENSE", "payload.asi"]:
        shutil.copyfile(OUT / item, resources / item)
    run(*flags, "-arch", "x86_64", "-arch", "arm64", "-mmacosx-version-min=12.0",
        "-fobjc-arc", SRC / "mac.mm", "-framework", "AppKit", "-framework",
        "UniformTypeIdentifiers", "-o", binary)
    run("codesign", "--force", "--sign", "-", app)
    run("codesign", "--verify", "--strict", app)
    run(binary, "--verify")
    archive = OUT / (NAME + "macOS-Wine.zip")
    run("ditto", "-c", "-k", "--keepParent", app, archive)
    return archive


if __name__ == "__main__":
    prepare(Path(sys.argv[1]))
    if os.name == "nt":
        artifact = windows()
    elif sys.platform == "darwin":
        artifact = mac()
    else:
        sys.exit("Build on Windows or macOS")
    print(hashlib.sha256(artifact.read_bytes()).hexdigest(), artifact.name)
