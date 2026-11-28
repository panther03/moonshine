"""Exercise the launcher's actual power dispatch with observable storage and UI hooks."""
import ctypes
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from test_nested_menu_focus import function

ROOT = Path(__file__).resolve().parents[1]


class LauncherPowerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        directory = tempfile.TemporaryDirectory(prefix="moonshine-loader-power-")
        cls.addClassCleanup(directory.cleanup)
        work = Path(directory.name)
        base = ROOT / "launcher/loader"
        menu = (base / "source/menu.c").read_text(encoding="utf-8")
        settings = (base / "source/SusamuneMenu.c").read_text(encoding="utf-8")
        global_source = (base / "source/global.c").read_text(encoding="utf-8")
        header = (base / "include/menu.h").read_text(encoding="utf-8")
        enum = header[header.index("enum LauncherPowerRequest {"):].split("};", 1)[0] + "};"
        cls.menu = menu
        harness = r'''
#include <stdbool.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
typedef int s32;
enum { DEV_SD, DEV_USB, SYS_POWEROFF_STANDBY = 5, TRUE = 1, FR_OK = 0 };
static jmp_buf finished;
static char calls[32], ErrorLine[256];
static int count, wiiU, stmFailure;
static bool IniDirty, CanSave = true;
static const char *LauncherDev = "sd";
static struct { bool powerButtonShutdown; } gIni;
static void *background;
static void record(char code) { calls[count++] = code; calls[count] = 0; }
static int SusamuneIniSave(const char *device) { record('s'); return FR_OK; }
static const char *SusamuneText(const char *text) { return text; }
static bool IsWiiU(void) { return wiiU != 0; }
static void SusamuneMusicShutdown(void) { record('m'); }
static void SusamuneThemeShutdown(void **asset) { record('t'); }
static void GRRLIB_FreeTexture(void *asset) { record('x'); }
static void FreeLauncherFont(void) { record('f'); }
static void GRRLIB_Exit(void) { record('g'); }
static void closeLog(void) { record('l'); }
static int UnmountDevice(int drive) { record(drive == DEV_SD ? 'd' : 'u'); return 0; }
static void gprintf(const char *text) {}
static void VIDEO_SetBlack(int black) { record('b'); }
static void VIDEO_Flush(void) { record('v'); }
static void VIDEO_WaitVSync(void) { record('w'); }
static s32 STM_ShutdownToStandby(void) {
    record('h');
    if (stmFailure) return -1;
    longjmp(finished, 1);
}
static void SYS_ResetSystem(int mode, int a, int b) {
    record(mode == SYS_POWEROFF_STANDBY && !a && !b ? 'p' : '!');
    longjmp(finished, 1);
}
static void usleep(unsigned usec) {}
'''
        harness += enum + "\nvolatile enum LauncherPowerRequest Shutdown;\n"
        for text, signature in (
            (menu, "void SetShutdown("), (menu, "void HandleWiiMoteEvent("),
            (settings, "static bool SaveIfDirty("), (settings, "bool SusamuneMenuPrepareShutdown("),
            (global_source, "void CloseDevices(void)"), (global_source, "void LoaderShutdown("),
        ):
            harness += function(text, signature) + "\n"
        harness += r'''
__declspec(dllexport) const char *shutdown_test(int physical, int enabled, int wii_u, int dirty, int fail_stm) {
    count = 0; calls[0] = 0; Shutdown = LAUNCHER_POWER_NONE;
    gIni.powerButtonShutdown = enabled; IniDirty = dirty; wiiU = wii_u; stmFailure = fail_stm;
    if (physical) SetShutdown();
    HandleWiiMoteEvent(0);
    if (!setjmp(finished)) LoaderShutdown();
    return calls;
}
'''
        source = work / "power.c"
        source.write_text(harness, encoding="utf-8")
        compiler = shutil.which("gcc") or "C:/msys64/mingw64/bin/gcc.exe"
        env = dict(os.environ, PATH=str(Path(compiler).parent) + os.pathsep + os.environ["PATH"])
        output = source.with_suffix(".dll")
        subprocess.run([compiler, "-std=c99", "-O2", "-shared", "-static", str(source), "-o", str(output)],
                       check=True, env=env)
        cls.lib = ctypes.CDLL(str(output))
        cls.addClassCleanup(lambda: ctypes.windll.kernel32.FreeLibrary(ctypes.c_void_p(cls.lib._handle)))
        cls.lib.shutdown_test.restype = ctypes.c_char_p

    def test_quick_shutdown_saves_dirty_settings_and_closes_both_devices(self):
        self.assertEqual(self.lib.shutdown_test(1, 1, 0, 1, 0), b"slduh")
        self.assertEqual(self.lib.shutdown_test(1, 1, 0, 0, 0), b"lduh")

    def test_stm_failure_falls_back_without_reopening_storage(self):
        self.assertEqual(self.lib.shutdown_test(1, 1, 0, 1, 1), b"slduhp")

    def test_off_remote_and_wii_u_requests_keep_full_teardown(self):
        for physical, enabled, wii_u in ((1, 0, 0), (0, 1, 0), (1, 1, 1)):
            with self.subTest(physical=physical, enabled=enabled, wii_u=wii_u):
                self.assertEqual(self.lib.shutdown_test(physical, enabled, wii_u, 1, 0), b"smtxfgldubvwp")

    def test_error_prompt_keeps_its_homebrew_channel_action(self):
        prompt = function(self.menu, "void ShowMessageScreenAndWaitForPower(")
        self.assertIn("if (Shutdown)\n\t\t\tExitToLoader(0);", prompt)
        self.assertNotIn("LoaderShutdown(", prompt)


if __name__ == "__main__":
    unittest.main()
