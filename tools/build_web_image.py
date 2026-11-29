"""Keep the matching LittleFS image alongside the firmware in a normal VS Code build."""
from SCons.Script import COMMAND_LINE_TARGETS

Import("env")

if not COMMAND_LINE_TARGETS or "buildprog" in COMMAND_LINE_TARGETS:
    image = env.DataToBin("$BUILD_DIR/${ESP32_FS_IMAGE_NAME}", "$PROJECT_DATA_DIR")
    env.AlwaysBuild(image)
    env.Depends(env.Alias("buildprog"), image)
