# PlatformIO pre-build script.
# 1. Enable the Cortex-M4 FPU (hard-float ABI). The FreeRTOS GCC/ARM_CM4F port
#    refuses to build without it; compiler, assembler and linker must agree.
# 2. Take GROUP_ID from backend/.env (if present) so the firmware topics always
#    match the broker ACL and the ingestion service (single source of truth).
import re
from pathlib import Path

Import("env")  # noqa: F821  (provided by PlatformIO/SCons)

FPU_FLAGS = ["-mfpu=fpv4-sp-d16", "-mfloat-abi=hard"]
env.Append(CCFLAGS=FPU_FLAGS, ASFLAGS=FPU_FLAGS, LINKFLAGS=FPU_FLAGS)  # noqa: F821

env_file = Path(env.subst("$PROJECT_DIR")).parent / "backend" / ".env"  # noqa: F821
group_id = None
if env_file.exists():
    for line in env_file.read_text(encoding="utf-8").splitlines():
        m = re.match(r"^\s*GROUP_ID\s*=\s*([a-z0-9-]{1,32})\s*$", line)
        if m:
            group_id = m.group(1)
if group_id:
    env.Append(CPPDEFINES=[("APP_GROUP_ID", env.StringifyMacro(group_id))])  # noqa: F821
    print(f"ReagentGuard: GROUP_ID '{group_id}' from backend/.env")
else:
    print("ReagentGuard: backend/.env has no GROUP_ID; using APP_GROUP_ID from app_config.h")
