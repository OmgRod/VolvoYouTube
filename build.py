#!/usr/bin/env python3
"""Build and run VolvoYouTube.

  python build.py setup          install the Python helpers (PySide6, ziglang, pillow, cryptography)
  python build.py win            start the Windows app (same QML UI as the car)
  python build.py win --shots <dir>   render the live pages to PNG files and exit
  python build.py check-win      check the Windows app files and PySide6 import
  python build.py test           build and run the shared core unit tests
  python build.py sensus-sim     build sensus_sim.dll and run the C Sensus simulator
  python build.py package        build build/pkg: the app folder as it sits on the car unit
  python build.py car <XX>       the same, then build/car/VolvoYouT_v0.1.0.vbf (USB install)
  python build.py clean          delete the build folder

The Windows app needs Python 3.9+ and PySide6. The Sensus build (`package`,
`car`) also needs ziglang. `python build.py setup` installs all helpers.
The `test` and `package` builds use gcc/g++ from PATH for the host side.
Double-click run-windows.bat to start the Windows app.

Visual Studio presets: open VolvoYouTube.sln and pick a configuration in the
toolbar. See README.md, section "Visual Studio".
"""
import glob
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "ihu"))
import manifest  # noqa: E402
import toolchain  # noqa: E402

_CLONED_SDK = os.path.normpath(os.path.join(HERE, "..", "OpenIHU", "sdk"))
SDK = _CLONED_SDK if os.path.isdir(_CLONED_SDK) else os.path.join(HERE, "ihu", "openihu")
OUT, SRC, CORE, BR = (os.path.join(HERE, *p) for p in (("build",), ("src",), ("core",), ("third_party", "bearssl")))
CONF = manifest.read_conf(os.path.join(HERE, "app.conf"))
BR_FLAGS = "-w -DBR_USE_WIN32_RAND=0 -DBR_USE_WIN32_TIME=0 -DBR_USE_UNIX_TIME=0 -DBR_USE_URANDOM=0 -DBR_USE_GETENTROPY=0 -DBR_LE_UNALIGNED=0 -DBR_BE_UNALIGNED=0".split()


def run(cmd, **kw):
    subprocess.check_call(cmd, **kw)


def compile_all(jobs):
    """[(command, source, object)]: several at a time, if older than any source"""
    own = [f for d in ("src", "core", "ihu") for f in glob.glob(os.path.join(HERE, d, "**", "*.*"), recursive=True)
           if f.endswith((".h", ".py", ".spec", ".imports", ".s"))]
    newest = max([os.path.getmtime(f) for f in own] + [os.path.getmtime(os.path.join(HERE, "app.conf"))])
    todo = [j for j in jobs if not os.path.isfile(j[2]) or os.path.getmtime(j[2]) < max(newest, os.path.getmtime(j[1]))]
    print("compiling %d of %d files" % (len(todo), len(jobs)))

    def one(j):
        r = subprocess.run(j[0] + ["-c", "-o", j[2], j[1]], capture_output=True, text=True)
        return r.returncode, os.path.basename(j[1]) + "\n" + r.stderr.strip() if r.stderr.strip() else ""
    with ThreadPoolExecutor(min(8, os.cpu_count() or 4)) as pool:
        results = list(pool.map(one, todo))
    for code, text in results:
        if text:
            print(text)
    if any(code for code, _ in results):
        sys.exit("FAILED")


def program():
    out = os.path.join(OUT, "ihu")
    br_out = os.path.join(out, "br")
    os.makedirs(br_out, exist_ok=True)
    os.makedirs(os.path.join(out, "inc"), exist_ok=True)
    tc = toolchain.Ihu(SDK, out)
    tc.imports("coredll", [os.path.join(SDK, "spec", "coredll.spec"), os.path.join(HERE, "ihu", "coredll_auto.spec")])
    tc.cxx_imports("qt", os.path.join(SRC, "qt.imports"))
    tc.cflags.append("-ffile-prefix-map=%s=." % HERE)
    tc.cflags.append("-DVU_IHU=1")
    inc = ["-I", os.path.join(HERE, "ihu", "libc"), "-I", os.path.join(HERE, "qml"), "-I", CORE,
           "-I", os.path.join(BR, "inc")]
    obj = lambda f, *d: os.path.join(out, *d, os.path.splitext(os.path.basename(f))[0] + ".o")
    br_inc = ["-I", os.path.join(BR, "src"), "-I", os.path.join(BR, "inc"),
              "-I", os.path.join(HERE, "ihu", "libc")]
    br_src = sorted(glob.glob(os.path.join(BR, "src", "**", "*.c"), recursive=True))
    jobs = [(tc.cc + tc.cflags + BR_FLAGS + br_inc, f, obj(f, "br")) for f in br_src]
    jobs += [(tc.cc + tc.cflags + inc + ["-Wall", "-Wextra"], f, obj(f)) for f in sorted(glob.glob(os.path.join(CORE, "*.c")))]
    jobs += [(tc.cc + tc.cflags + inc + ["-Wall", "-Wextra"], f, obj(f)) for f in sorted(glob.glob(os.path.join(SRC, "*.c")))]
    jobs += [(tc.cxx + tc.cflags + tc.cxxflags + inc + ["-Wall"], f, obj(f)) for f in sorted(glob.glob(os.path.join(SRC, "*.cpp")))]
    compile_all(jobs)
    return tc.link(CONF["ViewProcess"], [j[2] for j in jobs], ["coredll", "qt"])


def package():
    exe = program()
    pkg = os.path.join(OUT, "pkg")
    shutil.rmtree(pkg, ignore_errors=True)
    shutil.copytree(os.path.join(HERE, "qml"), os.path.join(pkg, "qml"))
    shutil.copy(exe, pkg)
    for f in glob.glob(os.path.join(HERE, "assets", "*.png")):
        shutil.copy(f, pkg)
    for name in ("README.md", "LICENSE", "THIRD-PARTY.md"):
        path = os.path.join(HERE, name)
        if os.path.exists(path):
            shutil.copy(path, pkg)
    manifest.write_manifest(CONF, os.path.join(pkg, "ManifestFile.ini"))
    print("package folder %s (%d kB)" % (pkg, sum(os.path.getsize(os.path.join(r, f)) for r, _, fs in os.walk(pkg) for f in fs) // 1024))
    return pkg


def car(letters):
    pkg, out = package(), os.path.join(OUT, "car")
    lzss = os.path.join(OUT, "lzss.exe" if os.name == "nt" else "lzss")
    run(toolchain.zig("cc") + ["-O2", "-w", "-o", lzss, os.path.join(HERE, "tools", "lzss.c")])
    shutil.rmtree(out, ignore_errors=True)
    run([sys.executable, os.path.join(HERE, "tools", "deploy-vbf.py"), "pack", pkg, out, "--lzss", lzss,
         "--sw-version", letters, "--app-version", CONF["VersionName"]])


# ---- Windows host builds ----

def host_obj(src, out_dir, cc, flags):
    os.makedirs(out_dir, exist_ok=True)
    obj = os.path.join(out_dir, os.path.splitext(os.path.basename(src))[0] + ".o")
    if not os.path.isfile(obj) or os.path.getmtime(obj) < max(os.path.getmtime(src), os.path.getmtime(__file__)):
        run([cc, "-O2"] + flags + ["-c", src, "-o", obj])
    return obj


REQUIREMENTS = os.path.join(HERE, "requirements.txt")


def setup():
    """Install the Python helpers in requirements.txt."""
    print("installing Python helpers from", REQUIREMENTS)
    run([sys.executable, "-m", "pip", "install", "--upgrade", "-r", REQUIREMENTS])
    print("done. Start the Windows app with:  python build.py win")


def win(extra):
    """Start the Windows app (platform/windows/app.py)."""
    try:
        import PySide6  # noqa: F401
    except ImportError:
        sys.exit("PySide6 is missing. Run:  python build.py setup")
    script = os.path.join(HERE, "platform", "windows", "app.py")
    sys.exit(subprocess.call([sys.executable, script] + list(extra)))


def check_win():
    """Check the Python sources and the Qt platform plugin without opening a window."""
    script = os.path.join(HERE, "platform", "windows", "app.py")
    run([sys.executable, "-m", "py_compile", script])
    run([sys.executable, script, "--check"])
    print("Windows app check passed")


def sensus_sim(run_host=True):
    """Build sensus_sim.dll (native Windows C core + app.c + BearSSL) and run the QML-only host."""
    sim_dir = os.path.join(OUT, "sensus_sim")
    br_dir = os.path.join(sim_dir, "br")
    os.makedirs(br_dir, exist_ok=True)
    inc = ["-I", os.path.join(HERE, "platform", "sensus_sim"), "-I", CORE, "-I", SRC, "-I", os.path.join(BR, "inc")]
    br_inc = ["-I", os.path.join(BR, "src"), "-I", os.path.join(BR, "inc")]
    br_flags = ["-w", "-DBR_USE_WIN32_RAND=1", "-DBR_USE_WIN32_TIME=1"]
    obj = lambda f, d=sim_dir: os.path.join(d, os.path.splitext(os.path.basename(f))[0] + ".o")
    br_src = sorted(glob.glob(os.path.join(BR, "src", "**", "*.c"), recursive=True))
    src_c = [os.path.join(SRC, f) for f in ("app.c", "cache.c", "settings.c", "trust_anchors.c", "log.c")]
    shim = os.path.join(HERE, "platform", "sensus_sim", "sensus_win_shim.c")
    jobs = [(["gcc", "-O2", "-std=c99"] + br_flags + br_inc, f, obj(f, br_dir)) for f in br_src]
    jobs += [(["gcc", "-O2", "-std=c99"] + inc, f, obj(f)) for f in sorted(glob.glob(os.path.join(CORE, "*.c")))]
    jobs += [(["gcc", "-O2", "-std=c99"] + inc, f, obj(f)) for f in src_c]
    jobs += [(["gcc", "-O2", "-std=c99"] + inc, shim, obj(shim))]
    compile_all(jobs)
    dll = os.path.join(sim_dir, "sensus_sim.dll")
    run(["gcc", "-shared", "-o", dll] + [j[2] for j in jobs] + ["-lws2_32", "-ladvapi32", "-lshell32"])
    print("built", dll)
    if run_host:
        run([sys.executable, os.path.join(HERE, "platform", "sensus_sim", "sim_host.py")])


def test():
    out_dir = os.path.join(OUT, "host")
    core_objs = [host_obj(f, out_dir, "gcc", ["-std=c99"]) for f in sorted(glob.glob(os.path.join(CORE, "*.c")))]
    test_obj = host_obj(os.path.join(HERE, "tests", "core_test.cpp"), out_dir, "g++", ["-std=c++17"])
    exe = os.path.join(out_dir, "core_test.exe")
    run(["g++", "-o", exe, test_obj] + core_objs)
    print("built", exe)
    run([exe])


if __name__ == "__main__":
    if sys.version_info < (3, 9):
        sys.exit("Python 3.9 or later is needed")
    a = sys.argv[1:]
    if not a or a[0] in ("-h", "--help", "help"):
        print(__doc__)
    elif a == ["setup"]:
        setup()
    elif a[0] == "win":
        win(a[1:])
    elif a == ["check-win"]:
        check_win()
    elif a == ["test"]:
        test()
    elif a == ["sensus-sim"]:
        sensus_sim(True)
    elif a == ["sensus-sim", "--build-only"]:
        sensus_sim(False)
    elif a == ["package"]:
        package()
    elif len(a) == 2 and a[0] == "car":
        car(a[1])
    elif a == ["clean"]:
        shutil.rmtree(OUT, ignore_errors=True)
        print("cleaned", OUT)
    else:
        print(__doc__)
        sys.exit(2)
