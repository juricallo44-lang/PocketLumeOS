# Build LVGL's TJpgDec (R0.03) with JD_FASTDECODE 1 instead of the 0 that
# LVGL 8.3 ships with.
#
# With JD_FASTDECODE 0 a block that has no AC coefficients is stored as
# (uint8_t)(DC / 256 + 128) without saturation, so a flat block whose value
# rounds below black wraps to near white. The camera preview showed this as
# white blocks in the dark corners of the picture, most often at low JPEG
# quality. With 1 the block values stay 16-bit until the colour conversion,
# which saturates them; it is also the level TJpgDec recommends for 32-bit
# MCUs. The setting is a plain #define in tjpgdcnf.h, so it cannot be set
# from build_flags: this script edits that line in the installed library
# before every build. The work area grows to about 4.4 KB (callers use 6 KB).
import os
import re

Import("env")

CONF = os.path.join(env.subst("$PROJECT_LIBDEPS_DIR"), env.subst("$PIOENV"),
                    "lvgl", "src", "extra", "libs", "sjpg", "tjpgdcnf.h")
SJPG = os.path.join(env.subst("$PROJECT_LIBDEPS_DIR"), env.subst("$PIOENV"),
                    "lvgl", "src", "extra", "libs", "sjpg", "lv_sjpg.c")

if not os.path.isfile(CONF):
    print("tjpgd_config: %s not found; is lvgl in lib_deps?" % CONF)
    env.Exit(1)

with open(CONF, "rb") as f:
    text = f.read().decode("utf-8")
fixed, n = re.subn(r"(#define[ \t]+JD_FASTDECODE[ \t]+)0\b", r"\g<1>1", text)
if n:
    with open(CONF, "wb") as f:
        f.write(fixed.encode("utf-8"))
    print("tjpgd_config: JD_FASTDECODE set to 1")
elif not re.search(r"#define[ \t]+JD_FASTDECODE[ \t]+1\b", text):
    print("tjpgd_config: no JD_FASTDECODE 0/1 line in %s" % CONF)
    env.Exit(1)

# With JD_FASTDECODE 1, jd_prepare() needs up to ~4.4 KB of work buffer,
# which overflows LVGL's default 4096-byte TJPGD_WORKBUFF_SIZE (JDR_MEM1).
if os.path.isfile(SJPG):
    with open(SJPG, "rb") as f:
        stext = f.read().decode("utf-8")
    sfixed, sn = re.subn(r"(#define[ \t]+TJPGD_WORKBUFF_SIZE[ \t]+)4096\b", r"\g<1>6144", stext)
    if sn:
        with open(SJPG, "wb") as f:
            f.write(sfixed.encode("utf-8"))
        print("tjpgd_config: lv_sjpg.c TJPGD_WORKBUFF_SIZE set to 6144")
