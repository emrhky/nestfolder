"""Run from the repo root with VitaSDK on PATH and Python unicorn installed."""
import struct, subprocess, tempfile
from pathlib import Path
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM
from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_SP, UC_ARM_REG_PC, UC_ARM_REG_R0

with tempfile.TemporaryDirectory() as tmp:
    elf = Path(tmp)/"arm.elf"
    raw = elf.with_suffix(".bin")
    subprocess.check_call(["arm-vita-eabi-gcc","-O2","-Wall","-Wextra","-ffunction-sections",
        "-fdata-sections","-fno-builtin","-nostdlib","-Wl,--gc-sections,-Ttext=0x81000000,-e,run_tests",
        "installer/test/arm.c","-lc","-lgcc","-o",elf])
    subprocess.check_call(["arm-vita-eabi-objcopy","-O","binary",elf,raw])
    entry = struct.unpack_from("<I",elf.read_bytes(),24)[0]
    cpu = Uc(UC_ARCH_ARM,UC_MODE_ARM)
    from unicorn.arm_const import UC_ARM_REG_C1_C0_2, UC_ARM_REG_FPEXC
    cpu.reg_write(UC_ARM_REG_C1_C0_2, 0xf00000)
    cpu.reg_write(UC_ARM_REG_FPEXC, 0x40000000)
    cpu.mem_map(0x81000000,0x200000)
    cpu.mem_write(0x81000000,raw.read_bytes())
    cpu.reg_write(UC_ARM_REG_SP,0x811ff000)
    cpu.reg_write(UC_ARM_REG_LR,0x81100000)
    cpu.emu_start(entry,0x81100000,count=50000000)
    assert cpu.reg_read(UC_ARM_REG_PC)==0x81100000, "instruction budget exceeded"
    line=cpu.reg_read(UC_ARM_REG_R0)
    assert line==0, f"ARM assertion failed at arm.c:{line}"
    print("PASS ARM mock navigation x1000, reference counts, preview retention, vector guards, IDs, profiles and Thumb branches")
