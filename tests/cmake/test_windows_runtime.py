"""CMake runtime deployment regressions; run with Python unittest on Windows."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
MODULE = ROOT / "cmake/WindowsDllTargets.cmake"
MAKE = Path(os.environ.get("SIGFLOW_TEST_MAKE", str(ROOT / "3rd/build-tools/mingw32-make.exe")))
COMPILER = Path(os.environ.get("SIGFLOW_TEST_MINGW_ROOT", ROOT / "3rd/mingw-msvcrt/mingw64")) / "bin/g++.exe"

@unittest.skipUnless(os.name == "nt" and MAKE.exists(), "requires a working Windows Make")
class RuntimeTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="sigflow-runtime-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.build = self.root / "build"

    def run_cmake(self, *args, ok=True):
        result = subprocess.run(["cmake", *map(str,args)], capture_output=True, text=True)
        if ok:
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        else:
            self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        return result.stdout + result.stderr

    def project(self, body):
        (self.root / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.21)\nproject(RuntimeFixture NONE)\n'
            f'include("{MODULE.as_posix()}")\n' + body, encoding="utf-8")
        return self.run_cmake("-S", self.root, "-B", self.build,
                              "-G", "MinGW Makefiles", f"-DCMAKE_MAKE_PROGRAM={MAKE.as_posix()}")

    def test_incremental_build_repairs_deleted_and_overwritten_dll(self):
        (self.root / "runtime.dll").write_bytes(b"correct")
        self.project('''add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/app.exe"
 COMMAND "${CMAKE_COMMAND}" -E touch "${CMAKE_BINARY_DIR}/app.exe")
add_custom_target(app DEPENDS "${CMAKE_BINARY_DIR}/app.exe")
sigflow_add_runtime_stage(stage "${CMAKE_BINARY_DIR}" "${CMAKE_SOURCE_DIR}/runtime.dll")
add_dependencies(app stage)
''')
        self.run_cmake("--build", self.build, "--target", "app")
        dll = self.build / "runtime.dll"
        exe_time = (self.build / "app.exe").stat().st_mtime_ns
        dll.unlink()
        self.run_cmake("--build", self.build, "--target", "app")
        self.assertEqual(dll.read_bytes(), b"correct")
        dll.write_bytes(b"wrong")
        self.run_cmake("--build", self.build, "--target", "app")
        self.assertEqual(dll.read_bytes(), b"correct")
        self.assertEqual((self.build / "app.exe").stat().st_mtime_ns, exe_time)

    def test_prebuilt_wx_uses_only_selected_configuration(self):
        wx = self.root / "wx"
        for config, data in [("debug/bin", b"debug"), ("bin", b"release")]:
            (wx / config).mkdir(parents=True)
            (wx / config / "same.dll").write_bytes(data)
        for config in ("Debug", "Release"):
            libdir = wx / ("debug/lib" if config == "Debug" else "lib")
            libdir.mkdir(parents=True)
            for name in ("wxbase331u_gcc_custom.dll", "wxbase331ud_gcc_custom.dll"):
                (libdir / name).write_bytes(name.encode())
            self.project(f'''sigflow_collect_wx_runtime(dlls "${{CMAKE_SOURCE_DIR}}/wx" "${{CMAKE_SOURCE_DIR}}/wx/{"debug/" if config == "Debug" else ""}lib" "{config}")
sigflow_add_runtime_stage(stage "${{CMAKE_BINARY_DIR}}/{config}" ${{dlls}})
''')
            self.run_cmake("--build", self.build, "--target", "stage")
            self.assertEqual((self.build / config / "same.dll").read_bytes(), config.lower().encode())
            debug = self.build / config / "wxbase331ud_gcc_custom.dll"
            release = self.build / config / "wxbase331u_gcc_custom.dll"
            self.assertEqual(debug.exists(), config == "Debug")
            self.assertEqual(release.exists(), config == "Release")

    def test_missing_runtime_is_an_error(self):
        self.project('sigflow_add_runtime_stage(stage "${CMAKE_BINARY_DIR}" "${CMAKE_SOURCE_DIR}/missing.dll")\n')
        output = self.run_cmake("--build", self.build, "--target", "stage", ok=False)
        self.assertIn("missing.dll", output)

    @unittest.skipUnless(COMPILER.exists(), "requires local GCC")
    def test_audit_target_builds_app_and_checks_only_its_runtime_directory(self):
        (self.root / "tools").mkdir()
        shutil.copy(ROOT / "tools/check_pe_import_names.py", self.root / "tools")
        (self.root / "main.cpp").write_text("int main() { return 0; }\n")
        self.project(f'''set(CMAKE_CXX_COMPILER "{COMPILER.as_posix()}")
enable_language(CXX)
add_executable(probe main.cpp)
target_link_options(probe PRIVATE -static)
set_target_properties(probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${{CMAKE_BINARY_DIR}}/app bin")
sigflow_add_runtime_audit(probe)
''')
        self.run_cmake("--build", self.build, "--target", "sigflow_check_runtime")
        report = json.loads((self.build / "runtime-audit.json").read_text(encoding="utf-8"))
        self.assertTrue(report["all_normal_static_checks_passed"])
        self.assertEqual(report["mode"], "ISOLATED_NO_EXTRA_DIR")
        self.assertEqual([Path(d) for d in report["runtime_dirs"]], [self.build / "app bin"])

    @unittest.skipUnless(COMPILER.exists(), "requires local GCC")
    def test_toolchain_uses_existing_mingw_make_name(self):
        script = self.root / "toolchain.cmake"
        toolchain = ROOT / "cmake/toolchains/mingw-gcc.cmake"
        script.write_text(f'''set(SIGFLOW_MINGW_ROOT "{COMPILER.parent.parent.as_posix()}" CACHE PATH "")
include("{toolchain.as_posix()}")
if(NOT EXISTS "${{CMAKE_MAKE_PROGRAM}}")
 message(FATAL_ERROR "Toolchain selected nonexistent make: ${{CMAKE_MAKE_PROGRAM}}")
endif()
''', encoding="utf-8")
        self.run_cmake("-P", script)

    @unittest.skipUnless(COMPILER.exists(), "requires local GCC")
    def test_wrong_mingw_root_rejected_and_empty_root_inferred(self):
        script = self.root / "probe.cmake"
        script.write_text(f'''include("{MODULE.as_posix()}")
set(CMAKE_CXX_COMPILER "{COMPILER.as_posix()}")
set(SIGFLOW_MINGW_ROOT "${{ROOT_OVERRIDE}}")
sigflow_gcc_runtime(dlls)
file(WRITE "${{CMAKE_CURRENT_LIST_DIR}}/result.txt" "${{dlls}}")
''', encoding="utf-8")
        output = self.run_cmake(f"-DROOT_OVERRIDE={self.root.as_posix()}", "-P", script, ok=False)
        self.assertIn("SIGFLOW_MINGW_ROOT", output)
        self.run_cmake("-P", script)
        self.assertIn("libstdc++-6.dll", (self.root / "result.txt").read_text())

if __name__ == "__main__":
    unittest.main()
