#!/usr/bin/env python3
"""
Builds and emulates the KorraOS Battery Protection patch for:
  MCU_STM32F0_Korra_D5_v5.19_20171116.bin
  SHA-256: 6ff6e9a5234b0b6096775928e2d4ac6aa58729d0282bbbdf00e8d56597ba13bc

Uses the real GNU ARM Cortex-M0 assembler (Thumb-1) and verifies every single
instruction & state transition in an exact ARMv6-M Thumb-1 CPU emulator before
anything is ever written to hardware.
"""

import argparse
import hashlib
import os
import shutil
import struct
import subprocess
import tempfile

HOST_BIN = os.environ.get("KORRA_HOST_BIN", "")
AS = ""
LD = ""
OBJCOPY = ""
OBJDUMP = ""

STOCK_BIN = os.environ.get("KORRA_STOCK_MCU", "")
STOCK_SHA256 = "6ff6e9a5234b0b6096775928e2d4ac6aa58729d0282bbbdf00e8d56597ba13bc"
OUT_BIN = os.environ.get("KORRA_OUT_MCU", "/tmp/MCU_STM32F0_Korra_D5_v5.19_BatProt.bin")


def resolve_tool(name: str, host_bin: str) -> str:
    if host_bin:
        cand = os.path.join(host_bin, f"arm-buildroot-linux-gnueabihf-{name}")
        if os.path.isfile(cand):
            return cand
    for prefix in ("arm-buildroot-linux-gnueabihf-", "arm-none-eabi-", "arm-linux-gnueabihf-"):
        found = shutil.which(prefix + name)
        if found:
            return found
    raise FileNotFoundError(f"ARM toolchain binary not found for '{name}' (set --toolchain-bin or KORRA_HOST_BIN)")

PATCH_BASE = 0x0800CB00
FINAL_SIZE = 0x0000CD00  # 52,480 bytes (exact 256-byte multiple; well below 0xFC00 config page)

# Verified stock addresses (Thumb bit clear for file offsets; +1 for BX/BLX)
ADDR_UART_DEFAULT_HOOK = 0x40D0  # stock: f000 fbef (bl 0x48b2)
ADDR_BQ_GATE_HOOK      = 0x6BC4  # stock: f7ff fee8 (bl 0x6998) inside 0x6BBE bq_set_chg_cfg
ADDR_TICK_HOOK         = 0x26A6  # stock: f003 fec3 (bl 0x6430) inside 0x2674 1s battery task

ASM_SRC = r"""
    .syntax unified
    .cpu cortex-m0
    .thumb

    .equ SRAM_BP,       0x20000E60   /* [0..1]=magic 0x5042, [2]=mode, [3]=paused */
    .equ BP_MAGIC,      0x5042
    .equ BAT_PCT_ADDR,  0x200002D8   /* uint16_t battery_percent (0..100) */
    .equ RX_BUF_ADDR,   0x200004F8   /* uint8_t  rx_buf[] */
    .equ RX_IDX_ADDR,   0x200005E2   /* uint8_t  rx_idx */
    .equ RX_LEN_ADDR,   0x20000635   /* uint8_t  rx_len */
    .equ USART1_BASE,   0x40013800

    .equ FN_CHG_CTRL,   0x0800234D   /* stock charging controller 0x234C */
    .equ FN_READ_CURR,  0x08006431   /* stock BQ27xxx read_current 0x6430 */
    .equ FN_BQ_READ,    0x08006999   /* stock BQ2419x read_reg(reg) 0x6998 */
    .equ FN_BQ_SETCHG,  0x08006BBF   /* stock BQ2419x set_chg_cfg(en) 0x6BBE */
    .equ FN_UART_ACK,   0x080074BD   /* stock send 0xEE ACK 0x74BC */
    .equ FN_USART_SEND, 0x08009B41   /* stock USART_SendData 0x9B40 */
    .equ FN_USART_FLAG, 0x08009BA5   /* stock USART_GetFlagStatus 0x9BA4 */
    .equ LBL_UART_UNK,  0x080048B3   /* stock default unknown cmd label 0x48B2 */
    .equ LBL_UART_DONE, 0x080048C5   /* stock post-cmd epilogue label 0x48C4 */

    .section .text
    .global patch_uart_dispatch
    .global patch_bq_chg_gate
    .global patch_bat_tick

/* --------------------------------------------------------------------------
 * Entry 1: Hooked from 0x40D0 (default case of UART command switch in 0x400C)
 * On entry: r0 = command byte. Parent prologue was `push {r7, lr}`.
 * Must preserve r4..r7 and SP, and exit by jumping to LBL_UART_DONE or LBL_UART_UNK.
 * -------------------------------------------------------------------------- */
    .thumb_func
patch_uart_dispatch:
    cmp     r0, #0x2E
    beq     .L_cmd_set
    cmp     r0, #0x2F
    beq     .L_cmd_get
    /* Unknown command -> jump to stock handler 0x48B2 */
    ldr     r1, =LBL_UART_UNK
    bx      r1

.L_cmd_set:
    push    {r4, r5}
    /* Advance rx_idx to argument byte (exact same logic as stock 0x2D at 0x4876) */
    ldr     r4, =RX_IDX_ADDR
    ldrb    r1, [r4, #0]
    adds    r1, r1, #1
    strb    r1, [r4, #0]
    ldr     r2, =RX_LEN_ADDR
    ldrb    r2, [r2, #0]
    movs    r5, #0                  /* default arg = 0 if truncated */
    cmp     r1, r2
    bhs     .L_got_arg
    ldr     r3, =RX_BUF_ADDR
    ldrb    r5, [r3, r1]
.L_got_arg:
    /* Validate arg: allow 0 (off), 1 (basic), 2 (max 80%), or 50..99 (custom) */
    cmp     r5, #2
    bls     .L_arg_ok
    cmp     r5, #50
    blo     .L_arg_bad
    cmp     r5, #99
    bls     .L_arg_ok
.L_arg_bad:
    movs    r5, #0
.L_arg_ok:
    ldr     r4, =SRAM_BP
    ldr     r0, =BP_MAGIC
    strh    r0, [r4, #0]
    strb    r5, [r4, #2]            /* mode = arg */
    cmp     r5, #0
    bne     .L_set_eval
    /* Mode 0 (Off): clear paused and immediately resume stock charging */
    movs    r0, #0
    strb    r0, [r4, #3]
    ldr     r3, =FN_CHG_CTRL
    blx     r3
    b       .L_set_ack
.L_set_eval:
    bl      patch_eval
.L_set_ack:
    ldr     r3, =FN_UART_ACK
    blx     r3
    bl      patch_send_status
    pop     {r4, r5}
    ldr     r0, =LBL_UART_DONE
    bx      r0

.L_cmd_get:
    /* Advance rx_idx past the 1-byte dummy arg of the 3-byte [0xB0, 0x2F, 0x00] frame */
    ldr     r1, =RX_IDX_ADDR
    ldrb    r0, [r1, #0]
    adds    r0, r0, #1
    strb    r0, [r1, #0]
    ldr     r3, =FN_UART_ACK
    blx     r3
    bl      patch_send_status
    ldr     r0, =LBL_UART_DONE
    bx      r0

/* --------------------------------------------------------------------------
 * Helper: send 4-byte UART frame [0xA0, 0x21, mode, paused]
 * -------------------------------------------------------------------------- */
    .thumb_func
patch_send_byte:
    push    {r4, lr}
    movs    r4, r0
    ldr     r0, =USART1_BASE
    uxth    r1, r4
    ldr     r3, =FN_USART_SEND
    blx     r3
.L_tx_wait:
    ldr     r0, =USART1_BASE
    movs    r1, #0x80               /* USART_FLAG_TXE */
    ldr     r3, =FN_USART_FLAG
    blx     r3
    cmp     r0, #0
    beq     .L_tx_wait
    pop     {r4, pc}

    .thumb_func
patch_send_status:
    push    {r4, r5, lr}
    ldr     r4, =SRAM_BP
    ldrh    r0, [r4, #0]
    ldr     r1, =BP_MAGIC
    cmp     r0, r1
    beq     .L_st_valid
    movs    r4, #0
    movs    r5, #0
    b       .L_st_tx
.L_st_valid:
    ldrb    r5, [r4, #3]            /* paused */
    ldrb    r4, [r4, #2]            /* mode */
.L_st_tx:
    movs    r0, #0xA0
    bl      patch_send_byte
    movs    r0, #0x21
    bl      patch_send_byte
    movs    r0, r4
    bl      patch_send_byte
    movs    r0, r5
    bl      patch_send_byte
    pop     {r4, r5, pc}

/* --------------------------------------------------------------------------
 * Entry 2: Hooked from 0x6BC4 inside 0x6BBE bq_set_chg_cfg(en)
 * Stock 0x6BBE: push {r3,r4,r5,lr}; movs r5, r0; movs r0, #1; bl <HERE>
 * If r5 == 1 and Battery Protection is active & paused, forces r5 = 0!
 * Never alters r5 == 0 (safety / thermal disable always respected).
 * Calls stock bq2419x_read_reg(1) and returns its result in r0.
 * -------------------------------------------------------------------------- */
    .thumb_func
patch_bq_chg_gate:
    push    {r0, r4, lr}
    cmp     r5, #1
    bne     .L_gate_pass
    ldr     r4, =SRAM_BP
    ldrh    r1, [r4, #0]
    ldr     r2, =BP_MAGIC
    cmp     r1, r2
    bne     .L_gate_pass
    ldrb    r1, [r4, #2]            /* mode */
    cmp     r1, #0
    beq     .L_gate_pass
    ldrb    r1, [r4, #3]            /* paused */
    cmp     r1, #1
    bne     .L_gate_pass
    movs    r5, #0                  /* block enabling charge while paused */
.L_gate_pass:
    pop     {r0, r4}                /* restore r0 (#1) and r4; lr still on stack */
    ldr     r3, =FN_BQ_READ
    blx     r3
    pop     {pc}

/* --------------------------------------------------------------------------
 * Entry 3: Hooked from 0x26A6 inside 0x2674 (periodic ~1s gas gauge task)
 * Evaluates Battery Protection hysteresis, then runs stock read_current().
 * -------------------------------------------------------------------------- */
    .thumb_func
patch_bat_tick:
    push    {r4, lr}
    bl      patch_eval
    ldr     r3, =FN_READ_CURR
    blx     r3
    pop     {r4, pc}

/* --------------------------------------------------------------------------
 * Core hysteresis evaluator (Samsung One UI 6.1 Basic / Maximum / Custom)
 * -------------------------------------------------------------------------- */
    .thumb_func
patch_eval:
    push    {r4, r5, r6, lr}
    ldr     r4, =SRAM_BP
    ldrh    r0, [r4, #0]
    ldr     r1, =BP_MAGIC
    cmp     r0, r1
    bne     .L_ev_done
    ldrb    r5, [r4, #2]            /* r5 = mode */
    cmp     r5, #0
    beq     .L_ev_done

    /* Read fresh battery percentage (0..100) from 0x200002D8 */
    ldr     r0, =BAT_PCT_ADDR
    ldrh    r6, [r0, #0]            /* r6 = bat_pct */

    /* Hard safety floor: if bat_pct < 20 or > 100 (uninitialized), always allow charge */
    cmp     r6, #20
    blo     .L_ev_force_resume
    cmp     r6, #100
    bhi     .L_ev_force_resume

    /* Map mode -> (r0 = stop_pct, r1 = resume_pct) */
    cmp     r5, #1
    bne     .L_chk_m2
    movs    r0, #100                /* Basic: stop 100%, resume 95% */
    movs    r1, #95
    b       .L_have_thr
.L_chk_m2:
    cmp     r5, #2
    bne     .L_chk_custom
    movs    r0, #80                 /* Maximum: stop 80%, resume 75% */
    movs    r1, #75
    b       .L_have_thr
.L_chk_custom:
    cmp     r5, #50
    blo     .L_ev_done
    cmp     r5, #99
    bhi     .L_ev_done
    movs    r0, r5                  /* Custom: stop N%, resume (N-5)% */
    subs    r1, r5, #5

.L_have_thr:
    /* If bat_pct >= stop_pct -> set paused=1 and ensure REG01[4]==0 */
    cmp     r6, r0
    blo     .L_not_over
    movs    r2, #1
    strb    r2, [r4, #3]            /* paused = 1 */
    b       .L_enforce_pause

.L_not_over:
    ldrb    r2, [r4, #3]            /* r2 = paused */
    cmp     r2, #0
    beq     .L_ev_done              /* not paused & below stop_pct -> normal */
    /* Currently paused: resume only if bat_pct <= resume_pct */
    cmp     r6, r1
    bls     .L_ev_force_resume

.L_enforce_pause:
    /* Only write I2C if BQ2419x REG01 bit 4 (CHG_CONFIG) is currently 1 */
    movs    r0, #1
    ldr     r3, =FN_BQ_READ
    blx     r3
    movs    r1, #0x10
    tst     r0, r1
    beq     .L_ev_done
    movs    r0, #0
    ldr     r3, =FN_BQ_SETCHG
    blx     r3
    b       .L_ev_done

.L_ev_force_resume:
    ldrb    r2, [r4, #3]
    cmp     r2, #0
    beq     .L_ev_done
    movs    r2, #0
    strb    r2, [r4, #3]            /* paused = 0 */
    ldr     r3, =FN_CHG_CTRL        /* let stock controller re-enable safely */
    blx     r3

.L_ev_done:
    pop     {r4, r5, r6, pc}

    .ltorg
"""


def encode_thumb_bl(src_addr: int, dst_addr: int) -> bytes:
    """Encode ARMv6-M 32-bit Thumb BL instruction (range +/-4 MiB)."""
    off = dst_addr - (src_addr + 4)
    assert -(1 << 22) <= off < (1 << 22) and (off & 1) == 0, f"BL out of range: {off}"
    imm22 = (off >> 1) & 0x3FFFFF
    hw1 = 0xF000 | ((imm22 >> 11) & 0x07FF)
    hw2 = 0xF800 | (imm22 & 0x07FF)
    return struct.pack("<HH", hw1, hw2)


def assemble_patch():
    with tempfile.TemporaryDirectory() as td:
        s_file = os.path.join(td, "patch.s")
        o_file = os.path.join(td, "patch.o")
        elf_file = os.path.join(td, "patch.elf")
        bin_file = os.path.join(td, "patch.bin")
        with open(s_file, "w") as f:
            f.write(ASM_SRC)
        subprocess.check_call([AS, "-mcpu=cortex-m0", "-mthumb", "-o", o_file, s_file])
        subprocess.check_call([LD, "-Ttext", hex(PATCH_BASE), "-o", elf_file, o_file])
        subprocess.check_call([OBJCOPY, "-O", "binary", elf_file, bin_file])
        nm = subprocess.check_output([OBJDUMP, "-t", elf_file], text=True)
        syms = {}
        for line in nm.splitlines():
            parts = line.split()
            if len(parts) >= 5 and parts[-1] in ("patch_uart_dispatch", "patch_bq_chg_gate", "patch_bat_tick", "patch_eval"):
                syms[parts[-1]] = int(parts[0], 16)
        dis = subprocess.check_output([OBJDUMP, "-d", elf_file], text=True)
        code = open(bin_file, "rb").read()
        return code, syms, dis


class ThumbM0Emulator:
    """Exact ARMv6-M Thumb-1 emulator for verifying our patched STM32F0 binary."""
    def __init__(self, flash_bytes: bytes):
        self.flash = bytearray(flash_bytes)
        self.sram = bytearray(0x2000)  # 8 KiB SRAM @ 0x20000000
        self.regs = [0] * 16
        self.n = self.z = self.c = self.v = 0
        self.bq_regs = {0: 0x26, 1: 0x11, 2: 0x60, 5: 0x8E}  # REG01 bit4=1 (charging)
        self.uart_tx = []
        self.chg_ctrl_calls = 0
        self.unk_cmd_jumped = False
        self.uart_done_jumped = False
        self.steps = 0

    def rd8(self, a):
        if 0x20000000 <= a < 0x20002000: return self.sram[a - 0x20000000]
        if 0x08000000 <= a < 0x08000000 + len(self.flash): return self.flash[a - 0x08000000]
        raise RuntimeError(f"Bad rd8 0x{a:08x}")

    def wr8(self, a, v):
        if 0x20000000 <= a < 0x20002000: self.sram[a - 0x20000000] = v & 0xFF; return
        raise RuntimeError(f"Bad wr8 0x{a:08x}")

    def rd16(self, a):
        assert (a & 1) == 0, f"Unaligned rd16 0x{a:08x}"
        return self.rd8(a) | (self.rd8(a + 1) << 8)

    def wr16(self, a, v):
        assert (a & 1) == 0, f"Unaligned wr16 0x{a:08x}"
        self.wr8(a, v & 0xFF); self.wr8(a + 1, (v >> 8) & 0xFF)

    def rd32(self, a):
        assert (a & 3) == 0, f"Unaligned rd32 0x{a:08x}"
        return self.rd16(a) | (self.rd16(a + 2) << 16)

    def wr32(self, a, v):
        assert (a & 3) == 0, f"Unaligned wr32 0x{a:08x}"
        self.wr16(a, v & 0xFFFF); self.wr16(a + 2, (v >> 16) & 0xFFFF)

    def set_nz(self, v):
        v &= 0xFFFFFFFF
        self.n = (v >> 31) & 1
        self.z = 1 if v == 0 else 0

    def add_flags(self, a, b):
        res = (a & 0xFFFFFFFF) + (b & 0xFFFFFFFF)
        r32 = res & 0xFFFFFFFF
        self.set_nz(r32)
        self.c = 1 if res > 0xFFFFFFFF else 0
        self.v = 1 if ((~(a ^ b) & (a ^ r32)) >> 31) & 1 else 0
        return r32

    def sub_flags(self, a, b):
        a &= 0xFFFFFFFF; b &= 0xFFFFFFFF
        res = a - b
        r32 = res & 0xFFFFFFFF
        self.set_nz(r32)
        self.c = 1 if a >= b else 0
        self.v = 1 if (((a ^ b) & (a ^ r32)) >> 31) & 1 else 0
        return r32

    def cond_ok(self, cond):
        return [
            self.z == 1, self.z == 0, self.c == 1, self.c == 0,
            self.n == 1, self.n == 0, self.v == 1, self.v == 0,
            self.c == 1 and self.z == 0, self.c == 0 or self.z == 1,
            self.n == self.v, self.n != self.v,
            self.z == 0 and self.n == self.v, self.z == 1 or self.n != self.v,
            True, True,
        ][cond]

    def run_until(self, start_pc, stop_addrs, max_steps=5000):
        self.regs[15] = start_pc & ~1
        self.steps = 0
        while self.steps < max_steps:
            pc = self.regs[15]
            if pc in stop_addrs:
                return pc
            # Intercept mocked hardware stock routines (while letting real 0x6BBE execute!)
            if pc == 0x08006998:  # bq2419x_read_reg(reg)
                self.regs[0] = self.bq_regs.get(self.regs[0], 0)
                self.regs[15] = self.regs[14] & ~1
                continue
            if pc == 0x080069F0:  # bq2419x_write_reg(reg, val)
                self.bq_regs[self.regs[0]] = self.regs[1] & 0xFF
                self.regs[15] = self.regs[14] & ~1
                continue
            if pc == 0x08006430:  # BQ27xxx read_current
                self.regs[0] = 0x1234
                self.regs[15] = self.regs[14] & ~1
                continue
            if pc == 0x080074BC:  # UART ACK 0xEE
                self.uart_tx.append(0xEE)
                self.regs[15] = self.regs[14] & ~1
                continue
            if pc == 0x08009B40:  # USART_SendData(usart, byte)
                assert self.regs[0] == 0x40013800
                self.uart_tx.append(self.regs[1] & 0xFF)
                self.regs[15] = self.regs[14] & ~1
                continue
            if pc == 0x08009BA4:  # USART_GetFlagStatus(usart, TXE)
                self.regs[0] = 1
                self.regs[15] = self.regs[14] & ~1
                continue
            if pc == 0x0800234C:  # stock charging controller -> calls REAL 0x6BBE(1)!
                self.chg_ctrl_calls += 1
                saved_lr = self.regs[14]
                self.regs[0] = 1
                self.regs[14] = 0x0800FFFF | 1
                self.run_until(0x08006BBE, {0x0800FFFE})
                self.regs[14] = saved_lr
                self.regs[15] = saved_lr & ~1
                continue

            self.steps += 1
            hw = self.rd16(pc)
            # 32-bit BL
            if (hw & 0xF800) == 0xF000:
                hw2 = self.rd16(pc + 2)
                if (hw2 & 0xD000) == 0xD000:
                    s = (hw >> 10) & 1
                    j1 = (hw2 >> 13) & 1
                    j2 = (hw2 >> 11) & 1
                    i1 = (~(j1 ^ s)) & 1
                    i2 = (~(j2 ^ s)) & 1
                    imm = (s << 24) | (i1 << 23) | (i2 << 22) | ((hw & 0x3FF) << 12) | ((hw2 & 0x7FF) << 1)
                    if s: imm -= (1 << 25)
                    self.regs[14] = (pc + 4) | 1
                    self.regs[15] = (pc + 4 + imm) & 0xFFFFFFFF
                    continue
                raise RuntimeError(f"Unsupported 32-bit op @ 0x{pc:08x}: {hw:04x} {hw2:04x}")

            self.regs[15] = pc + 2
            top5 = hw >> 11
            if (hw & 0xF800) == 0x2000:  # MOVS Rd, #imm8
                rd = (hw >> 8) & 7; v = hw & 0xFF
                self.regs[rd] = v; self.set_nz(v)
            elif (hw & 0xF800) == 0x2800:  # CMP Rn, #imm8
                rn = (hw >> 8) & 7; self.sub_flags(self.regs[rn], hw & 0xFF)
            elif (hw & 0xFE00) == 0x1C00:  # ADDS Rd, Rn, #imm3
                rd = hw & 7; rn = (hw >> 3) & 7; imm = (hw >> 6) & 7
                self.regs[rd] = self.add_flags(self.regs[rn], imm)
            elif (hw & 0xFE00) == 0x1E00:  # SUBS Rd, Rn, #imm3
                rd = hw & 7; rn = (hw >> 3) & 7; imm = (hw >> 6) & 7
                self.regs[rd] = self.sub_flags(self.regs[rn], imm)
            elif (hw & 0xF800) == 0x3000:  # ADDS Rd, #imm8
                rd = (hw >> 8) & 7; self.regs[rd] = self.add_flags(self.regs[rd], hw & 0xFF)
            elif (hw & 0xF800) == 0x3800:  # SUBS Rd, #imm8
                rd = (hw >> 8) & 7; self.regs[rd] = self.sub_flags(self.regs[rd], hw & 0xFF)
            elif (hw & 0xFFC0) == 0x0000:  # MOVS Rd, Rm (LSLS #0)
                rd = hw & 7; rm = (hw >> 3) & 7
                self.regs[rd] = self.regs[rm]; self.set_nz(self.regs[rd])
            elif (hw & 0xFFC0) == 0x4280:  # CMP Rn, Rm
                self.sub_flags(self.regs[hw & 7], self.regs[(hw >> 3) & 7])
            elif (hw & 0xFFC0) == 0x4200:  # TST Rn, Rm
                self.set_nz(self.regs[hw & 7] & self.regs[(hw >> 3) & 7])
            elif (hw & 0xFFC0) == 0x4000:  # ANDS Rd, Rm
                rd = hw & 7; self.regs[rd] &= self.regs[(hw >> 3) & 7]; self.set_nz(self.regs[rd])
            elif (hw & 0xFFC0) == 0x4300:  # ORRS Rd, Rm
                rd = hw & 7; self.regs[rd] |= self.regs[(hw >> 3) & 7]; self.set_nz(self.regs[rd])
            elif (hw & 0xFFC0) == 0xB2C0:  # UXTB Rd, Rm
                self.regs[hw & 7] = self.regs[(hw >> 3) & 7] & 0xFF
            elif (hw & 0xFFC0) == 0xB280:  # UXTH Rd, Rm
                self.regs[hw & 7] = self.regs[(hw >> 3) & 7] & 0xFFFF
            elif (hw & 0xF800) == 0x4800:  # LDR Rt, [PC, #imm8*4]
                rt = (hw >> 8) & 7; imm = (hw & 0xFF) << 2
                addr = ((pc + 4) & ~3) + imm
                self.regs[rt] = self.rd32(addr)
            elif (hw & 0xF800) == 0x7800:  # LDRB Rt, [Rn, #imm5]
                self.regs[hw & 7] = self.rd8(self.regs[(hw >> 3) & 7] + ((hw >> 6) & 0x1F))
            elif (hw & 0xF800) == 0x7000:  # STRB Rt, [Rn, #imm5]
                self.wr8(self.regs[(hw >> 3) & 7] + ((hw >> 6) & 0x1F), self.regs[hw & 7])
            elif (hw & 0xFE00) == 0x5C00:  # LDRB Rt, [Rn, Rm]
                self.regs[hw & 7] = self.rd8(self.regs[(hw >> 3) & 7] + self.regs[(hw >> 6) & 7])
            elif (hw & 0xF800) == 0x8800:  # LDRH Rt, [Rn, #imm5*2]
                self.regs[hw & 7] = self.rd16(self.regs[(hw >> 3) & 7] + (((hw >> 6) & 0x1F) << 1))
            elif (hw & 0xF800) == 0x8000:  # STRH Rt, [Rn, #imm5*2]
                self.wr16(self.regs[(hw >> 3) & 7] + (((hw >> 6) & 0x1F) << 1), self.regs[hw & 7])
            elif (hw & 0xFE00) == 0xB400:  # PUSH
                mask = hw & 0xFF; lr = (hw >> 8) & 1
                cnt = bin(mask).count("1") + lr
                self.regs[13] -= cnt * 4
                p = self.regs[13]
                for r in range(8):
                    if mask & (1 << r): self.wr32(p, self.regs[r]); p += 4
                if lr: self.wr32(p, self.regs[14])
            elif (hw & 0xFE00) == 0xBC00:  # POP
                mask = hw & 0xFF; pop_pc = (hw >> 8) & 1
                p = self.regs[13]
                for r in range(8):
                    if mask & (1 << r): self.regs[r] = self.rd32(p); p += 4
                if pop_pc:
                    tgt = self.rd32(p); p += 4
                    self.regs[15] = tgt & ~1
                self.regs[13] = p
            elif (hw & 0xF000) == 0xD000 and ((hw >> 8) & 0xF) < 14:  # B<cond>
                cond = (hw >> 8) & 0xF
                imm = hw & 0xFF
                if imm & 0x80: imm -= 256
                if self.cond_ok(cond): self.regs[15] = pc + 4 + (imm << 1)
            elif (hw & 0xF800) == 0xE000:  # B.N
                imm = hw & 0x7FF
                if imm & 0x400: imm -= 2048
                self.regs[15] = pc + 4 + (imm << 1)
            elif (hw & 0xFF87) == 0x4700:  # BX Rm
                rm = (hw >> 3) & 0xF
                self.regs[15] = self.regs[rm] & ~1
            elif (hw & 0xFF87) == 0x4780:  # BLX Rm
                rm = (hw >> 3) & 0xF
                self.regs[14] = (pc + 2) | 1
                self.regs[15] = self.regs[rm] & ~1
            elif hw == 0xBF00:  # NOP
                pass
            else:
                raise RuntimeError(f"Unsupported op @ 0x{pc:08x}: 0x{hw:04x}")
        raise RuntimeError(f"Max steps exceeded @ 0x{self.regs[15]:08x}")


def verify_emulation(patched_bin: bytes):
    e = ThumbM0Emulator(patched_bin)
    INIT_SP = 0x20000E58
    e.regs[13] = INIT_SP
    # Fill SRAM_BP with random garbage to simulate cold battery disconnect
    e.wr32(0x20000E60, 0xDEADBEEF)
    e.wr16(0x200002D8, 85)  # bat_pct = 85%

    def check_callee_saved(fn):
        e.regs[4], e.regs[5], e.regs[6], e.regs[7] = 0x11111111, 0x22222222, 0x33333333, 0x44444444
        sp0 = e.regs[13]
        res = fn()
        assert e.regs[13] == sp0, f"SP imbalance: {hex(e.regs[13])} != {hex(sp0)}"
        assert (e.regs[4], e.regs[5], e.regs[6], e.regs[7]) == (0x11111111, 0x22222222, 0x33333333, 0x44444444), "Callee-saved clobbered!"
        return res

    # Helper to call real 0x6BBE(en)
    def call_bq_setchg(en):
        def run():
            e.regs[0] = en
            e.regs[14] = 0x0800FFFD
            e.run_until(0x08006BBE, {0x0800FFFC})
        check_callee_saved(run)

    # Helper to call UART hook 0x40D0 with cmd & arg
    def call_uart(cmd, arg):
        def run():
            e.uart_tx.clear()
            e.wr8(0x200004F8, 0xB0)
            e.wr8(0x200004F9, cmd)
            e.wr8(0x200004FA, arg)
            e.wr8(0x200005E2, 1)  # rx_idx points at cmd
            e.wr8(0x20000635, 3)  # rx_len = 3
            e.regs[0] = cmd
            e.regs[14] = 0x0800FFFD
            return e.run_until(0x080040D0, {0x080048B2, 0x080048C4})
        return check_callee_saved(run)

    # Helper to call periodic tick hook 0x26A6
    def call_tick():
        def run():
            e.regs[14] = 0x0800FFFD
            e.run_until(0x080026A6, {0x080026AA})
            assert e.regs[0] == 0x1234, "read_current return value corrupted!"
        check_callee_saved(run)

    # 1. Cold boot garbage SRAM -> 100% stock behavior (charging enabled untouched)
    e.bq_regs[1] = 0x01
    call_bq_setchg(1)
    assert e.bq_regs[1] == 0x11, f"Cold boot should allow charging: {hex(e.bq_regs[1])}"
    call_tick()
    assert e.bq_regs[1] == 0x11
    print("  [PASS] E1: Cold boot (uninitialized SRAM) -> 100% stock behavior")

    # 2. Unknown UART command 0x33 -> jumps cleanly to stock 0x48B2
    stop = call_uart(0x33, 0x00)
    assert stop == 0x080048B2 and e.uart_tx == []
    print("  [PASS] E2: Unknown UART cmd 0x33 -> routed to stock 0x48B2")

    # 3. Enable Maximum (80%) at bat=70% -> stays charging, ACKs 0xEE + sends [A0 21 02 00]
    e.wr16(0x200002D8, 70)
    e.bq_regs[1] = 0x11
    stop = call_uart(0x2E, 2)
    assert stop == 0x080048C4 and e.rd8(0x200005E2) == 2
    assert e.uart_tx == [0xEE, 0xA0, 0x21, 0x02, 0x00], f"Bad tx: {e.uart_tx}"
    assert e.bq_regs[1] == 0x11
    print("  [PASS] E3: UART 0x2E 0x02 (Maximum 80%) @ 70% -> charging continues, status [A0 21 02 00]")

    # 4. Battery rises 79% -> still charging; 80% -> PAUSES charging (REG01[4]=0)!
    e.wr16(0x200002D8, 79); call_tick()
    assert e.bq_regs[1] == 0x11 and e.rd8(0x20000E63) == 0
    e.wr16(0x200002D8, 80); call_tick()
    assert e.bq_regs[1] == 0x01 and e.rd8(0x20000E63) == 1, f"Should stop @ 80%: reg1={hex(e.bq_regs[1])}"
    print("  [PASS] E4: Tick 79% -> 80% pauses charging (BQ2419x REG01: 0x11 -> 0x01, NVDC ON)")

    # 5. Stock firmware tries to re-enable charging via 0x6BBE(1) while paused -> BLOCKED!
    call_bq_setchg(1)
    assert e.bq_regs[1] == 0x01, "Gate failed to block 0x6BBE(1) while paused!"
    print("  [PASS] E5: Stock 0x6BBE(1) attempt while paused -> gated to 0")

    # 6. Hysteresis: 76% stays paused; 75% resumes via stock 0x234C!
    e.wr16(0x200002D8, 76); call_tick()
    assert e.bq_regs[1] == 0x01 and e.rd8(0x20000E63) == 1
    prev_c = e.chg_ctrl_calls
    e.wr16(0x200002D8, 75); call_tick()
    assert e.rd8(0x20000E63) == 0 and e.chg_ctrl_calls == prev_c + 1 and e.bq_regs[1] == 0x11
    print("  [PASS] E6: Hysteresis (76% stays paused, 75% resumes via stock 0x234C -> REG01=0x11)")

    # 7. Thermal safety: stock calls 0x6BBE(0) at 50% -> ALWAYS disables charging!
    e.wr16(0x200002D8, 50)
    call_bq_setchg(0)
    assert e.bq_regs[1] == 0x01
    print("  [PASS] E7: Stock thermal safety 0x6BBE(0) -> always passes through untouched")

    # 8. Basic mode (1: stop 100%, resume 95%)
    e.bq_regs[1] = 0x11; e.wr16(0x200002D8, 100)
    stop = call_uart(0x2E, 1)
    assert stop == 0x080048C4 and e.uart_tx == [0xEE, 0xA0, 0x21, 0x01, 0x01]
    assert e.bq_regs[1] == 0x01
    e.wr16(0x200002D8, 96); call_tick(); assert e.bq_regs[1] == 0x01
    e.wr16(0x200002D8, 95); call_tick(); assert e.bq_regs[1] == 0x11
    print("  [PASS] E8: Basic mode (stop 100%, hold 96%, resume 95%) verified")

    # 9. Custom mode (85%: stop 85%, resume 80%) + Query 0x2F
    e.bq_regs[1] = 0x11; e.wr16(0x200002D8, 86)
    stop = call_uart(0x2E, 85)
    assert stop == 0x080048C4 and e.uart_tx == [0xEE, 0xA0, 0x21, 85, 1] and e.bq_regs[1] == 0x01
    stop = call_uart(0x2F, 0)
    assert stop == 0x080048C4 and e.uart_tx == [0xEE, 0xA0, 0x21, 85, 1]
    e.wr16(0x200002D8, 81); call_tick(); assert e.bq_regs[1] == 0x01
    e.wr16(0x200002D8, 80); call_tick(); assert e.bq_regs[1] == 0x11
    print("  [PASS] E9: Custom 85% mode + Query 0x2F -> [EE A0 21 55 01] verified")

    # 10. Safety floor (< 20%) forces resume even if paused
    e.wr8(0x20000E63, 1); e.bq_regs[1] = 0x01
    e.wr16(0x200002D8, 12); call_tick()
    assert e.rd8(0x20000E63) == 0 and e.bq_regs[1] == 0x11
    print("  [PASS] E10: Low-battery safety floor (<20%) forces charging resume")

    # 11. Disable (0x2E 0x00) while paused -> immediately resumes charging
    e.wr16(0x200002D8, 85); call_tick(); assert e.bq_regs[1] == 0x01
    stop = call_uart(0x2E, 0)
    assert stop == 0x080048C4 and e.uart_tx == [0xEE, 0xA0, 0x21, 0, 0] and e.bq_regs[1] == 0x11
    print("  [PASS] E11: UART 0x2E 0x00 (Off) immediately clears pause & resumes charging")


def main():
    global AS, LD, OBJCOPY, OBJDUMP, STOCK_BIN, OUT_BIN
    ap = argparse.ArgumentParser(description="Build & emulate KorraOS Battery Protection STM32F0 MCU patch")
    ap.add_argument("--stock", default=STOCK_BIN, help="Path to legally obtained stock MCU_STM32F0_Korra_D5_v5.19_20171116.bin (or KORRA_STOCK_MCU)")
    ap.add_argument("--out", default=OUT_BIN, help="Output patched binary path (default: %(default)s)")
    ap.add_argument("--toolchain-bin", default=HOST_BIN, help="Directory containing arm-buildroot-linux-gnueabihf-* tools (or KORRA_HOST_BIN)")
    args = ap.parse_args()

    if not args.stock:
        ap.error("Provide --stock /path/to/MCU_STM32F0_Korra_D5_v5.19_20171116.bin or set KORRA_STOCK_MCU")
    STOCK_BIN = args.stock
    OUT_BIN = args.out
    AS = resolve_tool("as", args.toolchain_bin)
    LD = resolve_tool("ld", args.toolchain_bin)
    OBJCOPY = resolve_tool("objcopy", args.toolchain_bin)
    OBJDUMP = resolve_tool("objdump", args.toolchain_bin)

    stock = open(STOCK_BIN, "rb").read()
    got_sha = hashlib.sha256(stock).hexdigest()
    assert got_sha == STOCK_SHA256, f"Stock MCU hash mismatch: {got_sha}"

    code, syms, dis = assemble_patch()
    print(f"Assembled Cortex-M0 Thumb-1 patch: {len(code)} bytes @ 0x{PATCH_BASE:08x}")
    for k, v in sorted(syms.items()):
        print(f"  {k}: 0x{v:08x}")
    assert PATCH_BASE - 0x08000000 + len(code) <= FINAL_SIZE

    patched = bytearray(stock)
    patched.extend(b"\xFF" * (FINAL_SIZE - len(patched)))

    # Verify stock bytes at the 3 exact hook sites before patching!
    assert patched[ADDR_UART_DEFAULT_HOOK:ADDR_UART_DEFAULT_HOOK + 4] == bytes.fromhex("00f0effb"), "Hook A mismatch"
    assert patched[ADDR_BQ_GATE_HOOK:ADDR_BQ_GATE_HOOK + 4] == bytes.fromhex("fff7e8fe"), "Hook B mismatch"
    assert patched[ADDR_TICK_HOOK:ADDR_TICK_HOOK + 4] == bytes.fromhex("03f0c3fe"), "Hook C mismatch"

    # Install patch payload & 3 surgical 4-byte BL hooks
    off = PATCH_BASE - 0x08000000
    patched[off:off + len(code)] = code
    patched[ADDR_UART_DEFAULT_HOOK:ADDR_UART_DEFAULT_HOOK + 4] = encode_thumb_bl(0x08000000 + ADDR_UART_DEFAULT_HOOK, syms["patch_uart_dispatch"])
    patched[ADDR_BQ_GATE_HOOK:ADDR_BQ_GATE_HOOK + 4] = encode_thumb_bl(0x08000000 + ADDR_BQ_GATE_HOOK, syms["patch_bq_chg_gate"])
    patched[ADDR_TICK_HOOK:ADDR_TICK_HOOK + 4] = encode_thumb_bl(0x08000000 + ADDR_TICK_HOOK, syms["patch_bat_tick"])

    print("Running ARMv6-M Thumb-1 emulation verification (11 scenarios)...")
    verify_emulation(bytes(patched))

    with open(OUT_BIN, "wb") as f:
        f.write(patched)
    out_sha = hashlib.sha256(patched).hexdigest()
    print(f"SUCCESS! Wrote {OUT_BIN} ({len(patched)} bytes, SHA-256: {out_sha})")


if __name__ == "__main__":
    main()
