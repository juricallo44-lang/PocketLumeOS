# Replace the default Arduino-ESP32 bootloader with our custom ESP-IDF 5.5.4
# bootloader compiled with CONFIG_BOOTLOADER_FACTORY_RESET=y on GPIO 0 (BOOT,
# active LOW, 2s hold, OTA data erase only — keeps NVS and LittleFS intact).
# Used by both `pio run -t upload` and the merged `PocketlumeOS.factory.bin`.
import os
import shutil

Import("env")

custom_bl = os.path.join(env.subst("$PROJECT_DIR"), "boards", "bootloader_qio_80m_factory_gpio0.bin")

if os.path.isfile(custom_bl):
    build_bl = os.path.join(env.subst("$BUILD_DIR"), "bootloader.bin")

    def copy_custom_bootloader(source, target, env):
        os.makedirs(os.path.dirname(build_bl), exist_ok=True)
        shutil.copyfile(custom_bl, build_bl)
        print("Using custom factory-reset bootloader:", custom_bl)

    env.AddPostAction("$BUILD_DIR/bootloader.bin", copy_custom_bootloader)
    # Point 0x0 to our custom bootloader AND also include PocketlumeOS.bin at
    # 0x10000 (the protected `factory` partition) so Hold-BOOT recovery always
    # returns to PocketlumeOS even on fresh web-flasher installs.
    imgs = env.get("FLASH_EXTRA_IMAGES", [])
    new_imgs = []
    has_factory = False
    for offset, path in imgs:
        off_l = str(offset).lower()
        if off_l in ("0x0", "0x0000", "0"):
            new_imgs.append((offset, custom_bl))
        else:
            if off_l in ("0x10000", "0x010000"):
                has_factory = True
            new_imgs.append((offset, path))
    if not has_factory:
        new_imgs.append(("0x10000", env.subst("$BUILD_DIR/${PROGNAME}.bin")))
    env.Replace(FLASH_EXTRA_IMAGES=new_imgs)
