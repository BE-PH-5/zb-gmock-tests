#!/usr/bin/env python3
"""plants one bug at a time in a COPY of under_test/ and checks that a test catches it

tests that pass only mean something if they fail when the code is wrong. this copies
the whole repo to a temp folder, makes one small realistic mistake in the copied
firmware, rebuilds, runs the tests, and checks that the test named for that mistake
fails. then it puts the line back and moves on to the next one, so the real files
never get touched

usage (from the repo folder):
    python3 tools/plant_bugs.py
    python3 tools/plant_bugs.py --only stale      (only the bugs whose description has "stale")
    python3 tools/plant_bugs.py -- -DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=/path/to/googletest
(anything after -- gets passed to cmake when it configures)
"""

import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

# each bug: (file under under_test/, exact text, replacement, test that has to fail, what the mistake is)
BUGS = [
    ("mcp23017hal/SonarMcp.cpp",
     "constexpr float kUsPerCm = 58.0f;",
     "constexpr float kUsPerCm = 29.0f;",
     "SonarPolledTest.TenCentimetresIsWithinOneBusRead",
     "round-trip constant halved (cm come out doubled)"),
    ("mcp23017hal/SonarMcp.cpp",
     "  if (!mcp_.digitalWrite(trig_, false)) return false;\n"
     "  if (!mcp_.pinMode(trig_, McpPinMode::Output)) return false;\n",
     "  if (!mcp_.pinMode(trig_, McpPinMode::Output)) return false;\n"
     "  if (!mcp_.digitalWrite(trig_, false)) return false;\n",
     "SonarTest.BeginLatchesTrigLowBeforeMakingItAnOutput",
     "TRIG made an output before its latch is set low"),
    ("mcp23017hal/SonarMcp.cpp",
     "  Mcp23017::BusLock lock(mcp_);  // keep reads back-to-back\n",
     "",
     "SonarPolledTest.TenCentimetresIsWithinOneBusRead",
     "polled reads without holding the bus lock"),
    ("mcp23017hal/SonarMcp.cpp",
     "if (!ok || !exact_) return NAN;",
     "if (!ok) return NAN;",
     "SonarInterruptTest.MergedEdgesAreRejected",
     "merged (inexact) edges accepted as a reading"),
    ("zb_camera_module/main.cpp",
     "        xQueueReset(s_acks); // throw away late acks for older results\n",
     "",
     "SendResultTest.StaleAcksFillingTheQueueDontHideTheRealAck",
     "stale acks not cleared before a try"),
    ("zb_camera_module/main.cpp",
     "now - s_last_req_us < RESEND_WINDOW_US",
     "now - s_last_req_us <= RESEND_WINDOW_US",
     "ModuleTest.SameRequestTenSecondsLaterCountsAsNew",
     "resend window off by one"),
    ("zb_camera_module/main.cpp",
     "    send_ack(m->seq); // ack first, even for a resend: the first ack might be the thing that got lost\n",
     "",
     "ModuleTest.ResentRequestIsAckedAgainButOnlyOnePhotoIsTaken",
     "photo request never acked"),
    ("zb_camera_module/main.cpp",
     "    const esp_err_t err = classifier_classify(f.buf, f.len, &c);\n"
     "    cam_source_release(&f);\n",
     "    cam_source_release(&f);\n"
     "    const esp_err_t err = classifier_classify(f.buf, f.len, &c);\n",
     "ModuleTest.GoodPhotoIsClassifiedBeforeItIsReleased",
     "frame released before the classifier reads it"),
    ("zb_camera_module/main.cpp",
     "while ((waited = xTaskGetTickCount() - start) < wait && xQueueReceive",
     "while (xTaskGetTickCount() < start + wait && ((waited = xTaskGetTickCount() - start), true) && xQueueReceive",
     "SendResultTest.StillWorksWhenTheTickCountWrapsMidWait",
     "classic tick-wrap bug (compare against start + wait)"),
    ("zbcore_cam/main.cpp",
     "static const int CAM_PIN_PCLK = 36;",
     "static const int CAM_PIN_PCLK = 37;",
     "BenchTest.PinsMatchTheNewBoardSchematic",
     "PCLK on the wrong GPIO (still passes the compile-time pin checks)"),
    ("zbcore_cam/main.cpp",
     "static const uint32_t LINES_BETWEEN_PAUSES = 32;",
     "static const uint32_t LINES_BETWEEN_PAUSES = 64;",
     "BenchTest.BigPhotoPausesEvery32LinesSoTheWatchdogDoesntFire",
     "fewer watchdog pauses while printing a photo"),
    ("zbcore_cam/main.cpp",
     "        esp_camera_fb_return(fb);                      // always give the buffer back when im done with it\n",
     "",
     "BenchTest.WarmUpThenEveryFifthFrameIsSentAndEveryFrameIsReturned",
     "frame never returned to the driver"),
    # ---- refactored camera code (under_test/zbcore_cam_refactored) ----
    ("zbcore_cam_refactored/camera_app.cpp",
     "        handle_frame(fb, &counts);\n"
     "        esp_camera_fb_return(fb);                      // always give the buffer back when im done with it\n",
     "        esp_camera_fb_return(fb);                      // always give the buffer back when im done with it\n"
     "        handle_frame(fb, &counts);\n",
     "refactor_matches_original",
     "refactor: frame given back before handle_frame reads it"),
    ("zbcore_cam_refactored/camera_app.cpp",
     "static const uint32_t PHOTO_EVERY_N_FRAMES = 5;",
     "static const uint32_t PHOTO_EVERY_N_FRAMES = 4;",
     "RefactoredTest.EveryFifthFrameIsSentAndNumbered",
     "refactor: photo every 4th frame instead of 5th"),
    ("zbcore_cam_refactored/camera_app.cpp",
     "        config.fb_count = 2;",
     "        config.fb_count = 1;",
     "RefactoredTest.PsramPicksTheFrameSizeAndBuffers",
     "refactor: 1 frame buffer in psram instead of 2"),
    ("zbcore_cam_refactored/camera_app.cpp",
     "    if (!have_psram) {\n"
     "        ESP_LOGE(TAG, \"No PSRAM found, this board should have it, check the module (using 320x240 for now)\");\n"
     "    }\n",
     "",
     "RefactoredTest.StartCameraHandsTheDriverTheSameConfig",
     "refactor: missing-PSRAM error no longer logged"),
    ("zbcore_cam_refactored/camera_app.cpp",
     "        vTaskDelay(pdMS_TO_TICKS(FRAME_DELAY_MS));\n            continue;",
     "            continue;",
     "refactor_matches_original",
     "refactor: no 2 s wait after a missing frame (busy loop)"),
]


def run(cmd, cwd):
    return subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)


def main():
    args = sys.argv[1:]
    extra = args[args.index("--") + 1:] if "--" in args else []
    args = args[:args.index("--")] if "--" in args else args
    only = args[args.index("--only") + 1] if "--only" in args else ""
    bugs = [b for b in BUGS if only in b[4]]
    jobs = str(min(os.cpu_count() or 2, 8))
    src = Path(__file__).resolve().parent.parent
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp) / "repo"
        shutil.copytree(src, work, ignore=shutil.ignore_patterns("build", ".git"))
        print("configuring a scratch build (first time downloads GoogleTest)...")
        r = run(["cmake", "-S", ".", "-B", "build", *extra], work)
        if r.returncode:
            print(r.stdout)
            return 1
        r = run(["cmake", "--build", "build", "-j", jobs], work)
        if r.returncode:
            print(r.stdout)
            return 1
        r = run(["ctest", "--test-dir", "build", "--output-on-failure"], work)
        if r.returncode:
            print("tests already fail without any planted bug, fix that first:\n" + r.stdout)
            return 1

        missed = 0
        for path, old, new, test, what in bugs:
            f = work / "under_test" / path
            text = f.read_text()
            if text.count(old) != 1:
                print(f"SKIP  {path}: the line to change isn't there exactly once (code changed?)")
                missed += 1
                continue
            f.write_text(text.replace(old, new))
            b = run(["cmake", "--build", "build", "-j", jobs], work)
            if b.returncode:
                result = "caught at compile time"
                ok = True
            else:
                t = run(["ctest", "--test-dir", "build", "-R", "^" + test.replace(".", r"\.") + "$"], work)
                ok = t.returncode != 0
                result = f"{test} failed" if ok else f"NOT CAUGHT, {test} still passed"
            print(f"{'ok  ' if ok else 'MISS'}  {what}: {result}")
            missed += not ok
            f.write_text(text)  # put the original line back
        run(["cmake", "--build", "build", "-j", jobs], work)
        print(f"\n{len(bugs) - missed} of {len(bugs)} planted bugs caught")
        return 1 if missed else 0


if __name__ == "__main__":
    sys.exit(main())
