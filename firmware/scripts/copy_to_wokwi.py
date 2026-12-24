"""PlatformIO post-build script: copy the factory image + ELF next to the Wokwi config
(firmware/wokwi/<env>/). Keeping them outside .pio/ means the PlatformIO IDE cannot wipe them
when it cleans its build folder. These files embed the device private key: they are git-ignored."""
import os
import shutil
from pathlib import Path

Import("env")  # noqa: F821

def _copy(source, target, env):
    name = env.subst("$PIOENV")
    if name.endswith("-faulty") or name == "native":
        return
    # OTA release builds (FW_VERSION set, e.g. by tools/ota_release.py) must not replace the
    # base image Wokwi boots from - otherwise the van would already run the update it is offered.
    if os.environ.get("FW_VERSION", "1.0.0") != "1.0.0":
        return
    build = Path(env.subst("$BUILD_DIR"))
    dest = Path(env.subst("$PROJECT_DIR")) / "wokwi" / name
    if not dest.is_dir():
        return
    for f in ("firmware.factory.bin", "firmware.elf"):
        if (build / f).exists():
            shutil.copy2(build / f, dest / f)
    print(f"[wokwi] copied firmware.factory.bin + firmware.elf to {dest}")

env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", _copy)  # registered after the platform's merge step, so it runs after it
