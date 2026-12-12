/*
  This file is part of AVRtest -- A simple simulator for the
  AVR family of 8-bit microcontrollers designed to test the compiler.

  Copyright (C) 2019-2026 Free Software Foundation, Inc.

  AVRtest is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; either version 2 of the License, or
  (at your option) any later version.

  AVRtest is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with AVRtest; see the file COPYING.  If not, write to
  the Free Software Foundation, 59 Temple Place - Suite 330,
  Boston, MA 02111-1307, USA.  */

#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <ctype.h>
#include <math.h>

#include "testavr.h"
#include "options.h"
#include "host.h"

#ifdef WITH_MPFR
#include <mpfr.h>
#define AT_MPFR_VERSION \
  (1000 * (MPFR_VERSION_MAJOR) + 10 * (MPFR_VERSION_MINOR))
#endif // MPFR

#define IN_AVRTEST
#include "avrtest.h"

#define LEN_LOG_STRING      500
#define LEN_LOG_XFMT        500

// LOG_XXX logs to -log=FILE.
#define LOGPRINT(FMT, ...)                                      \
  do {                                                          \
    fprintf (program.log_stream, FMT, __VA_ARGS__);             \
    if (!log_unused && program.log_stream != stdout)            \
      printf (FMT, __VA_ARGS__);                                \
  } while (0)


ATTR_PRINTF(1,2)
static void log_add_ (const char *fmt, ...)
{
  va_list args;
  va_start (args, fmt);
  log_va (fmt, args);
  va_end (args);
}


#define log_add(...)            \
  do {                          \
      if (is_avrtest_log)       \
        log_add_ (__VA_ARGS__); \
    } while (0)

#define str_append(str, ...)                    \
  sprintf ((str) + strlen (str), __VA_ARGS__)

const layout_t
layout[LOG_X_sentinel] =
  {
    [LOG_STR_CMD]   = { 2, "%s",       false, false },
    [LOG_PSTR_CMD]  = { 2, "%s",       false, true  },
    [LOG_ADDR_CMD]  = { 2, " 0x%04x ", false, false },

    [LOG_FLOAT_CMD] = { 4, " %.6f ", false, false },
    [LOG_D64_CMD]   = { 8, " %.6f ", false, false },
    [LOG_F7T_CMD]   = { 2, " %s ",   false, false },

    [LOG_U8_CMD]  = { 1, " %u ", false, false },
    [LOG_U16_CMD] = { 2, " %u ", false, false },
    [LOG_U24_CMD] = { 3, " %u ", false, false },
    [LOG_U32_CMD] = { 4, " %u ", false, false },
    [LOG_U64_CMD] = { 8, " %llu ", false, false },

    [LOG_S8_CMD]  = { 1, " %d ", true,  false },
    [LOG_S16_CMD] = { 2, " %d ", true,  false },
    [LOG_S24_CMD] = { 3, " %d ", true,  false },
    [LOG_S32_CMD] = { 4, " %d ", true,  false },
    [LOG_S64_CMD] = { 8, " %lld ", true,  false },

    [LOG_X8_CMD]  = { 1, " 0x%02x ", false, false },
    [LOG_X16_CMD] = { 2, " 0x%04x ", false, false },
    [LOG_X24_CMD] = { 3, " 0x%06x ", false, false },
    [LOG_X32_CMD] = { 4, " 0x%08x ", false, false },
    [LOG_X64_CMD] = { 8, " 0x%016llx ", false, false },

    [LOG_UNSET_FMT_CMD]     = { 0, NULL, false, false },
    [LOG_SET_FMT_CMD]       = { 2, NULL, false, false },
    [LOG_SET_PFMT_CMD]      = { 2, NULL, false, true  },
    [LOG_SET_FMT_ONCE_CMD]  = { 2, NULL, false, false },
    [LOG_SET_PFMT_ONCE_CMD] = { 2, NULL, false, true  },

    [LOG_TAG_FMT_CMD]       = { 2, NULL, false, false },
    [LOG_TAG_PFMT_CMD]      = { 2, NULL, false, true  },
  };

static const layout_t lay_1 = { 1, NULL, false, false }; // 1 byte  in RAM.
static const layout_t lay_2 = { 2, NULL, false, false }; // 2 bytes in RAM.
static const layout_t lay_4 = { 4, NULL, false, false }; // 4 bytes in RAM.

/* Copy a string from AVR target to the host, but not more than
   LEN_MAX characters.  */

char*
read_string (char *p, unsigned addr, bool flash_p, size_t len_max)
{
  char c;
  size_t n = 0;
  if (flash_p
      && arch.flash_pm_offset
      && addr >= arch.flash_pm_offset)
    {
      // README states that LOG_PSTR etc. can be used to print strings in
      // flash.  This is ambiguous for devices that see flash in RAM:
      // A variable can reside in flash due to __flash or PROGMEM and
      // hence in .progmem.data, or it can be located in .rodata.
      // If the address appears as a .rodata address, then access RAM
      // space (which holds a copy of flash at arch.flash_pm_offset).
      flash_p = false;
    }

  byte *p_avr = cpu_address (addr, flash_p ? AR_FLASH : AR_RAM);

  while (++n < len_max && (c = *p_avr++))
    if (c != '\r')
      *p++ = c;

  *p = '\0';
  return p;
}


// IEEE-754 single
avr_float_t
decode_avr_float (unsigned val)
{
  // float =  s  bbbbbbbb mmmmmmmmmmmmmmmmmmmmmmm
  //         31
  // s = sign (1)
  // b = biased exponent
  // m = mantissa

  int one;
  const int DIG_MANT = 23;
  const int DIG_EXP  = 8;
  const int EXP_BIAS = 127;
  avr_float_t af;

  af.bits = (uint32_t) val;

  int r = (1 << DIG_EXP) -1;
  unsigned mant = af.mant = val & ((1 << DIG_MANT) -1);
  val >>= DIG_MANT;
  af.exp_biased = val & r;
  af.exp = af.exp_biased - EXP_BIAS;

  val >>= DIG_EXP;
  af.sign_bit = val & 1;

  // Denorm?
  if (af.exp_biased == 0)
    af.fclass = FT_DENORM;
  else if (af.exp_biased < r)
    af.fclass = FT_NORM;
  else if (mant == 0)
    af.fclass = FT_INF;
  else
    af.fclass = FT_NAN;

  switch (af.fclass)
    {
    case FT_NORM:
    case FT_DENORM:
      one = af.fclass == FT_NORM;
      af.mant1 = mant | (one << DIG_MANT);
      af.x = ldexp ((double) af.mant1, af.exp + 1 - one - DIG_MANT);
      af.x = copysign (af.x, af.sign_bit ? -1.0 : 1.0);
      break;
    case FT_NAN:
      af.x = nan ("");
      break;
    case FT_INF:
      af.x = af.sign_bit ? -HUGE_VAL : HUGE_VAL;
      break;
    }

  return af;
}


// IEEE-754 double
avr_float_t
decode_avr_double (uint64_t val)
{
  // double = s bbbbbbbbbbb mmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmm
  //         63
  // s = sign (1)
  // b = biased exponent
  // m = mantissa

  int one;
  const int DIG_MANT = 52;
  const int DIG_EXP  = 11;
  const int EXP_BIAS = 1023;
  avr_float_t af;

  af.bits = val;

  int r = (1 << DIG_EXP) -1;
  uint64_t mant = af.mant = val & (((uint64_t)1 << DIG_MANT) -1);
  val >>= DIG_MANT;
  af.exp_biased = val & r;
  af.exp = af.exp_biased - EXP_BIAS;

  val >>= DIG_EXP;
  af.sign_bit = val & 1;

  // Denorm?
  if (af.exp_biased == 0)
    af.fclass = FT_DENORM;
  else if (af.exp_biased < r)
    af.fclass = FT_NORM;
  else if (mant == 0)
    af.fclass = FT_INF;
  else
    af.fclass = FT_NAN;

  switch (af.fclass)
    {
    case FT_NORM:
    case FT_DENORM:
      one = af.fclass == FT_NORM;
      af.mant1 = mant | ((uint64_t)one << DIG_MANT);
      af.x = ldexp ((double) af.mant1, af.exp + 1 - one - DIG_MANT);
      af.x = copysign (af.x, af.sign_bit ? -1.0 : 1.0);
      break;
    case FT_NAN:
      af.x = nan ("");
      break;
    case FT_INF:
      af.x = af.sign_bit ? -HUGE_VAL : HUGE_VAL;
      break;
    }

  return af;
}


/* Read a value as unsigned from REGNO.  Bytesize (1..4) and signedness are
   determined by respective layout[].  If the value is signed a cast to
   signed will do the conversion.  */

unsigned
get_reg_value (int regno, const layout_t *lay)
{
  byte *p = cpu_address (regno, AR_REG);
  unsigned val = 0;

  if (lay->signed_p && (0x80 & p[lay->size - 1]))
    val = -1U;

  for (int n = lay->size; n;)
    val = (val << 8) | p[--n];

  return val;
}


/* Read a value as unsigned long long from REGNO.  Bytesize (1..8) and
   signedness are determined by respective layout[].  If the value is signed
   a cast to signed will do the conversion.  */

static unsigned long long
get_reg_value64 (int regno, const layout_t *lay)
{
  byte *p = cpu_address (regno, AR_REG);
  unsigned long long val = 0;

  if (lay->signed_p && (0x80 & p[lay->size - 1]))
    val = -1ull;

  for (int n = lay->size; n;)
    val = (val << 8) | p[--n];

  return val;
}


uint8_t get_reg_u8 (int r) { return get_reg_value (r, &layout[LOG_U8_CMD]); }
uint16_t get_reg_u16 (int r) { return get_reg_value (r, &layout[LOG_U16_CMD]); }
uint32_t get_reg_u32 (int r) { return get_reg_value (r, &layout[LOG_U32_CMD]); }
uint64_t get_reg_u64 (int r) { return get_reg_value64(r,&layout[LOG_U64_CMD]); }

int8_t get_reg_s8 (int r) { return get_reg_value (r, &layout[LOG_S8_CMD]); }
int16_t get_reg_s16 (int r) { return get_reg_value (r, &layout[LOG_S16_CMD]); }
int32_t get_reg_s32 (int r) { return get_reg_value (r, &layout[LOG_S32_CMD]); }
int64_t get_reg_s64 (int r) { return get_reg_value64(r,&layout[LOG_S64_CMD]); }


/* Write value VAL to register REGNO.  */

void
set_reg_value (int regno, int n_regs, uint64_t val)
{
  byte *p = cpu_address (regno, AR_REG);
  for (int i = 0; i < n_regs; ++i)
    {
      *p++ = val & 0xff;
      val >>= 8;
    }
}

void
set_mem_value (int addr, int n_regs, uint64_t val)
{
  byte *p = cpu_address (addr, AR_RAM);
  for (int i = 0; i < n_regs; ++i)
    {
      *p++ = val & 0xff;
      val >>= 8;
    }
}

/* Read a value as unsigned from ADDR.  Bytesize (1..4) and signedness
   are determined by respective layout[].  If the value is signed, then
   a cast to signed will do the conversion.  */

static unsigned
get_mem_value (unsigned addr, const layout_t *lay)
{
  bool flash_p = lay->in_rom;

  if (flash_p
      && arch.flash_pm_offset
      && addr >= arch.flash_pm_offset)
    {
      // "Flash" is ambiguous for devices that see flash in RAM:
      // A variable can reside in flash due to __flash or PRGMEM and
      // hence in .progmem.data, or it can be located in .rodata.
      // If the address appears as a .rodata address, then access RAM
      // (which holds a copy of flash at arch.flash_pm_offset).
      flash_p = false;
    }

  byte *p = cpu_address (addr, flash_p ? AR_FLASH : AR_RAM);
  unsigned val = 0;

  if (lay->signed_p && (0x80 & p[lay->size - 1]))
    val = -1U;

  for (int n = lay->size; n;)
    val = (val << 8) | p[--n];

  return val;
}


static uint8_t
get_mem_byte (unsigned addr)
{
  return get_mem_value (addr, & lay_1);
}

static uint64_t
get_ram_value (unsigned addr, int n_bytes)
{
  const byte *p = cpu_address (addr, AR_RAM);
  uint64_t v = 0;
  for (int i = n_bytes - 1; i >= 0; --i)
    v = 0x100 * v + p[i];
  return v;
}

uint8_t get_mem_u8 (int r) { return get_mem_value (r, &layout[LOG_U8_CMD]); }
uint16_t get_mem_u16 (int r) { return get_mem_value (r, &layout[LOG_U16_CMD]); }
uint32_t get_mem_u32 (int r) { return get_mem_value (r, &layout[LOG_U32_CMD]); }
uint64_t get_mem_u64 (int r) { return get_mem_value (r, &layout[LOG_U64_CMD]); }

int8_t get_mem_s8 (int r) { return get_mem_value (r, &layout[LOG_S8_CMD]); }
int16_t get_mem_s16 (int r) { return get_mem_value (r, &layout[LOG_S16_CMD]); }
int32_t get_mem_s32 (int r) { return get_mem_value (r, &layout[LOG_S32_CMD]); }
int64_t get_mem_s64 (int r) { return get_mem_value (r, &layout[LOG_S64_CMD]); }


void log_regs (void)
{
  int regno = 10 * is_tiny;

  log_add ("~~~    ");
  for (int r = 0; r < 10; ++r)
    log_add (" r0%d", r);
  log_add ("\n");

  for (int line = is_tiny; regno < 32; ++line)
    {
      log_add ("~~~ r%d0", line);
      for (int i = 0; i < 10 && regno < 32; ++i, ++regno)
        {
          uint8_t r = get_reg_u8 (regno);
          if (is_tiny && regno < 16)
            log_add ("%s", "    ");
          else
            log_add ("  %02x", r);
          if (regno == 31)
            {
              const uint16_t sp = (cpu.f_data()[addr_SPL]
                                   | (cpu.f_data()[1 + addr_SPL] << 8));
              const uint8_t sreg = cpu.f_data()[addr_SREG];
              log_add ("  SP=%04x", sp);
              log_add ("  SREG=%02x=", sreg);
              for (int s = 7; s >= 0; --s)
                log_add ("%c", sreg & (1 << s) ? s_SREG[s] : '-');
            }
        }
      log_add ("\n");
    }
}


void sys_log_regs (void)
{
  static unsigned long n_calls = 0;
  int regno = 10 * is_tiny;

  ++n_calls;
  log_add ("log_regs");

  LOGPRINT ("0x%s: GPRs #%lu#\n", pc_string (-4), n_calls);
  LOGPRINT ("%s", "~~~    ");
  for (int r = 0; r < 10; ++r)
    LOGPRINT (" r0%d", r);
  LOGPRINT ("%s", "\n");

  for (int line = is_tiny; regno < 32; ++line)
    {
      LOGPRINT ("~~~ r%d0", line);
      for (int i = 0; i < 10 && regno < 32; ++i, ++regno)
        {
          uint8_t r = get_reg_u8 (regno);
          if (is_tiny && regno < 16)
            LOGPRINT ("%s", "    ");
          else
            LOGPRINT ("  %02x", r);
          if (regno == 31)
            {
              const uint16_t sp = (cpu.f_data()[addr_SPL]
                                   | (cpu.f_data()[1 + addr_SPL] << 8));
              const uint8_t sreg = cpu.f_data()[addr_SREG];
              LOGPRINT ("  SP=%04x", sp);
              LOGPRINT ("  SREG=%02x=", sreg);
              for (int s = 7; s >= 0; --s)
                LOGPRINT ("%c", sreg & (1 << s) ? s_SREG[s] : '-');
            }
        }
      LOGPRINT ("%s", "\n");
    }
}


const char*
pc_string (int boff)
{
  static char str[20];
  sprintf (str, "%0*x", cpu.strlen_pc, cpu.pc * 2 + boff);
  return str;
}


ticks_port_t ticks_port;

static uint32_t
get_next_prand (void)
{
  // a prime m
  const uint32_t prand_m = 0xfffffffb;
  // phi (m)
  // uint32_t prand_phi_m = m-1; // = 2 * 5 * 19 * 22605091
  // a primitive root of (Z/m*Z)^*
  const uint32_t prand_root = 0xcafebabe;

  ticks_port_t *tp = &ticks_port;
  uint32_t value = tp->pvalue ? tp->pvalue : 1;
  return tp->pvalue = ((uint64_t) value * prand_root) % prand_m;
}

void
sys_ticks_cmd (int cfg)
{
  cfg &= 0xff;
  ticks_port_t *tp = &ticks_port;

  if (cfg & TICKS_RESET_ALL_CMD)
    {
      log_add ("ticks reset:");
      if (cfg & TICKS_RESET_CYCLES_CMD)
        {
          log_add (" cycles");
          tp->call.state = 0;
          tp->n_cycles = program.n_cycles;
        }
      if (cfg & TICKS_RESET_INSNS_CMD)
        {
          log_add (" insns");
          tp->n_insns = program.n_insns;
        }
      if (cfg & TICKS_RESET_PRAND_CMD)
        {
          log_add (" prand");
          tp->pvalue = 0;
        }
      return;
    }

  if (cfg == TICKS_CYCLES_CALL_CMD
      || cfg == TICKS_CYCLES_CALLEE_CMD)
    {
      tp->call.state = 1;
      tp->call.callee_only = cfg == TICKS_CYCLES_CALLEE_CMD;
      log_add ("ticks cycles call%s", tp->call.callee_only ? "ee" : "");
      return;
    }

  const char *what = "???";
  uint32_t value = 0;

  switch (cfg)
    {
    case TICKS_GET_CYCLES_CMD:
      if (tp->call.state == 3)
        {
          tp->call.state = 0;
          what = tp->call.callee_only ? "cycles.callee" : "cycles.call";
          value = tp->call.n_cycles;
        }
      else
        {
          what = "cycles";
          value = (uint32_t) (program.n_cycles - tp->n_cycles);
        }
      break;
    case TICKS_GET_INSNS_CMD:
      what = "insn";
      value = (uint32_t) (program.n_insns - tp->n_insns);
      break;
    case TICKS_GET_PRAND_CMD:
      what = "prand";
      value = get_next_prand ();
      break;
    case TICKS_GET_RAND_CMD:
      what = "rand";
      value = rand();
      value ^= (unsigned) rand() << 11;
      value ^= (unsigned) rand() << 22;
      break;
    }

  log_add ("ticks get %s: R22<-(%08x) = %u", what, value, value);

  set_reg_value (22, 4, value);
}


static void
sys_misc_u32 (uint8_t what)
{
  uint32_t a = get_reg_u32 (22);
  uint32_t b = get_reg_u32 (18);
  uint32_t c = 0;
  const char *op = "???";
  const char *name = "???";

  switch (what)
    {
    default:
      leave (LEAVE_USAGE, "unknown misc 32-bit arith function %u\n", what);

    case AVRTEST_MISC_mulu32: op = "*"; name = "mul";
      c = a * b;
      break;

    case AVRTEST_MISC_divu32: op = "/"; name = "div";
      c =  b == 0 ? UINT32_MAX : a / b;
      break;

    case AVRTEST_MISC_modu32: op = "%"; name = "mod";
      c = b == 0 ? a : a % b;
      break;
    }

  set_reg_value (22, 4, c);

  log_add (" arith %su32: %u=0x%x %s %u=0x%x = %u=0x%x", name,
           (unsigned) a, (unsigned) a, op, (unsigned) b, (unsigned) b,
           (unsigned) c, (unsigned) c);
}


static void
sys_misc_s32 (uint8_t what)
{
  int32_t a = get_reg_s32 (22);
  int32_t b = get_reg_s32 (18);
  int32_t c = 0;
  bool sign;
  const char *op = "???";
  const char *name = "???";

  switch (what)
    {
    default:
      leave (LEAVE_USAGE, "unknown misc 32-bit arith function %u\n", what);

    case AVRTEST_MISC_muls32: op = "*"; name = "mul";
      c = a * b;
      break;

    case AVRTEST_MISC_divs32: op = "/"; name = "div";
      sign = (a < 0) ^ (b < 0);
      c = 0?0
        : b == 0                    ? sign ? 1 : -1
        : a == INT32_MIN && b == -1 ? INT32_MIN
        : a / b;
      break;

    case AVRTEST_MISC_mods32: op = "%"; name = "mod";
      c = 0?0
        : b == 0                    ? a
        : a == INT32_MIN && b == -1 ? 0
        : a % b;
      break;
    }

  set_reg_value (22, 4, c);

  log_add (" arith %ss32: %d=0x%x %s %d=0x%x = %d=0x%x", name,
           (signed) a, (unsigned) (uint32_t) a, op, (signed) b,
           (unsigned) (uint32_t) b, (signed) c, (unsigned) (uint32_t) c);
}


static void
sys_misc_u64 (uint8_t what)
{
  uint64_t a = (uint64_t) get_reg_value64 (18, & layout[LOG_U64_CMD]);
  uint64_t b = (uint64_t) get_reg_value64 (10, & layout[LOG_U64_CMD]);
  uint64_t c = 0;
  const char *op = "???";
  const char *name = "???";

  switch (what)
    {
    default:
      leave (LEAVE_USAGE, "unknown misc 64-bit arith function %u\n", what);

    case AVRTEST_MISC_mulu64: op = "*"; name = "mul";
      c = a * b;
      break;

    case AVRTEST_MISC_divu64: op = "/"; name = "div";
      c =  b == 0 ? UINT64_MAX : a / b;
      break;

    case AVRTEST_MISC_modu64: op = "%"; name = "mod";
      c = b == 0 ? a : a % b;
      break;
    }

  set_reg_value (18, 8, c);

  log_add (" arith %su64: %llu=0x%llx %s %llu=0x%llx = %llu=0x%llx", name,
           (unsigned long long) a, (unsigned long long) a, op,
           (unsigned long long) b, (unsigned long long) b,
           (unsigned long long) c, (unsigned long long) c);
}


static void
sys_misc_s64 (uint8_t what)
{
  int64_t a = (int64_t) get_reg_value64 (18, & layout[LOG_S64_CMD]);
  int64_t b = (int64_t) get_reg_value64 (10, & layout[LOG_S64_CMD]);
  int64_t c = 0;
  bool sign;
  const char *op = "???";
  const char *name = "???";

  switch (what)
    {
    default:
      leave (LEAVE_USAGE, "unknown misc 64-bit arith function %u\n", what);

    case AVRTEST_MISC_muls64: op = "*"; name = "mul";
      c = a * b;
      break;

    case AVRTEST_MISC_divs64: op = "/"; name = "div";
      sign = (a < 0) ^ (b < 0);
      c = 0?0
        : b == 0                    ? sign ? 1LL : -1LL
        : a == INT64_MIN && b == -1 ? INT64_MIN
        : a / b;
      break;

    case AVRTEST_MISC_mods64: op = "%"; name = "mod";
      c = 0?0
        : b == 0                    ? a
        : a == INT64_MIN && b == -1 ? 0
        : a % b;
      break;
    }

  set_reg_value (18, 8, c);

  log_add (" arith %ss64: %lld=0x%llx %s %lld=0x%llx = %lld=0x%llx", name,
           (long long) a, (unsigned long long) a, op,
           (long long) b, (unsigned long long) b,
           (long long) c, (unsigned long long) c);
}


void
sys_log_dump (int what)
{
  what &= 0xff;
  if (what >= LOG_X_sentinel)
    {
      log_add ("log: invalid cmd %d\n", what);
      return;
    }

  static int fmt_once = 0;
  static char xfmt[LEN_LOG_XFMT];
  static char string[LEN_LOG_STRING];
  const layout_t *lay = & layout[what];
  unsigned val = get_reg_value (20, lay);
  const char *fmt = fmt_once ? xfmt : lay->fmt;

  if (fmt_once == 1)
    fmt_once = 0;

  switch (what)
    {
    default:
      log_add ("log %d-byte value", lay->size);
      LOGPRINT (fmt, val);
      break;

    case LOG_S64_CMD:
    case LOG_U64_CMD:
    case LOG_X64_CMD:
      log_add ("log %d-byte value", lay->size);
      LOGPRINT (fmt, get_reg_value64 (18, lay));
      break;

    case LOG_SET_FMT_ONCE_CMD:
    case LOG_SET_PFMT_ONCE_CMD:
      log_add ("log set format");
      fmt_once = 1;
      read_string (xfmt, val, lay->in_rom, sizeof (xfmt));
      break;

    case LOG_SET_FMT_CMD:
    case LOG_SET_PFMT_CMD:
      log_add ("log set format");
      fmt_once = -1;
      read_string (xfmt, val, lay->in_rom, sizeof (xfmt));
      break;

    case LOG_UNSET_FMT_CMD:
      log_add ("log unset format");
      fmt_once = 0;
      break;

    case LOG_PSTR_CMD:
    case LOG_STR_CMD:
      log_add ("log string");
      read_string (string, val, lay->in_rom, sizeof (string));
      LOGPRINT (fmt, string);
      break;

    case LOG_FLOAT_CMD:
      {
        log_add ("log float");
        avr_float_t af = decode_avr_float (val);
        LOGPRINT (fmt, af.x);
      }
      break;

    case LOG_D64_CMD:
      {
        log_add ("log double");
        avr_float_t af = decode_avr_double (get_reg_value64 (18, lay));
        LOGPRINT (fmt, af.x);
      }
      break;

    case LOG_F7T_CMD:
      {
        log_add ("log f7_t");

        char txt[200];
        const int n_mant = 7;
        const unsigned addr = val;
        const uint8_t flags = get_mem_byte (addr);
        const uint8_t m_sign  = 1 << 0;
        const uint8_t m_zero  = 1 << 1;
        const uint8_t m_nan   = 1 << 2;
        const uint8_t m_plusx = 1 << 3;
        const uint8_t m_inf   = 1 << 7;
        const uint8_t m_all = m_sign | m_inf | m_nan | m_zero | m_plusx;

        sprintf (txt, "{ flags = ");
        str_append (txt, flags <= 1 ? "%d" : "0x%02x", flags);
        str_append (txt, " [%c", (flags & m_sign) ? '-' : '+');
        if (flags & m_inf)   str_append (txt, ",Inf");
        if (flags & m_nan)   str_append (txt, ",NaN");
        if (flags & m_zero)  str_append (txt, ",Zero");
        if (flags & m_plusx) str_append (txt, ",PlusX");
        if (flags & ~m_all)  str_append (txt, ",???");

        uint64_t mant = 0;
        str_append (txt, "], mant = { 0x");
        for (int i = n_mant - 1; i >= 0; --i)
          {
            uint8_t b = get_mem_byte (addr + 1 + i);
            str_append (txt, "%02x ", b);
            mant = (mant << 8) | b;
          }
        // mant_bits = 56 = 1 + IEEE_mant_bits + 3
        const uint8_t msb = mant >> (8 * n_mant - 1);
        // Make mant such that it has 13 + 1 nibbles at the low end.
        mant <<= 1;
        const uint8_t lsn = mant & 0xf;
        // Make mant such that it has 13 nibbles at the low end.
        mant >>= 4;
        // mant = 0x1.[IEEE_mant_bits] | 3 extra f7 bits
        mant &= (UINT64_C(1) << 52) - 1;
        str_append (txt, "} = 0x%u.%013" PRIx64 "|%x, expo = %d }",
                    msb, mant, lsn, get_mem_s16 (addr + 1 + n_mant));
        LOGPRINT (fmt, txt);
      }
      break;
    }
}


static UNUSED int
is_special_ulp (const avr_float_t *x, const avr_float_t *y)
{
  if (x->fclass == FT_NAN && y->fclass == FT_NAN)
    return 0;
  else if (x->fclass == FT_INF && y->fclass == FT_INF
           && x->sign_bit == y->sign_bit)
    return 0;
  else if (x->fclass >= FT_INF || y->fclass >= FT_INF)
    return 12345;

  if (x->mant1 == 0 && y->mant1 == 0)
    return 0;

  return -1;
}

// Emulating IEEE single functions.

#if __SIZEOF_FLOAT__ != 4
#define NO_FEMUL "host has no 32-bit IEEE single"
#endif

#if !defined NO_FEMUL && __FLT_MANT_DIG__ != 24
#define NO_FEMUL "host IEEE single mantissa != 24 bits"
#endif

#if !defined NO_FEMUL && __FLT_MAX_EXP__ != 128
#define NO_FEMUL "host IEEE single max exponent != 128"
#endif

#if !defined NO_FEMUL                                   \
  && defined __FLOAT_WORD_ORDER__                       \
  && defined __ORDER_LITTLE_ENDIAN__                    \
  && __FLOAT_WORD_ORDER__ != __ORDER_BIG_ENDIAN__       \
  && __FLOAT_WORD_ORDER__ != __ORDER_LITTLE_ENDIAN__
#define NO_FEMUL "host IEEE single is not little endian"
#endif

#define PRIF "%e=%.6a"

#if defined NO_FEMUL
void sys_emul_float (uint8_t fid)
{
  log_add ("not supported: %s", NO_FEMUL);
  leave (LEAVE_IEEE32, "IEEE single emulation failed: %s", NO_FEMUL);
}

static void sys_misc_fxtof (uint8_t fid)
{
  log_add ("not supported: %s", NO_FEMUL);
  leave (LEAVE_IEEE32, "IEEE single emulation failed: %s", NO_FEMUL);
}

#else // float emulation is supported

static INLINE float
swap_float (float f)
{
#if __FLOAT_WORD_ORDER__ == __ORDER_BIG_ENDIAN__
  float s;
  uint8_t *ps = (uint8_t*) &s;
  const uint8_t *pf = (const uint8_t*) &f;
  ps[0] = pf[3];
  ps[3] = pf[0];
  ps[1] = pf[2];
  ps[2] = pf[1];
  return s;
#else
  return f;
#endif
}

float
get_reg_float (int regno)
{
  float f;
  memcpy (&f, cpu_address (regno, AR_REG), sizeof (float));
  return swap_float (f);
}

void
set_reg_float (int regno, float f)
{
  f = swap_float (f);
  memcpy (cpu_address (regno, AR_REG), &f, sizeof (float));
}

static UNUSED float
get_ram_float (const byte *cpu_addr)
{
  float f;
  memcpy (&f, cpu_addr, sizeof (float));
  return swap_float (f);
}

static UNUSED void
set_ram_float (byte *cpu_addr, float f)
{
  f = swap_float (f);
  memcpy (cpu_addr, &f, sizeof (float));
}

static avr_float_t
get_reg_avr_float (int regno)
{
  uint32_t rval;
  memcpy (&rval, cpu_address (regno, AR_REG), sizeof (rval));
  return decode_avr_float ((unsigned) rval);
}

/* Error of X in units of ULPs (unit in the last place / unit of least
   precision).  Y is the reference / assumed correct value.  */

static float
get_fulp (const avr_float_t *x, const avr_float_t *y)
{
  int iulp = is_special_ulp (x, y);
  if (iulp >= 0)
    return iulp;
  const uint32_t msb = (uint32_t) 1 << 31;
  uint32_t ix = x->bits;
  uint32_t iy = y->bits;
  if (ix & msb) ix = msb - ix;
  if (iy & msb) iy = msb - iy;
  return (float) ((int32_t) ix - (int32_t) iy);
}

static float
get_fprand (float lo, float hi)
{
  uint32_t u = get_next_prand() & 0x7fffffff;
  float x = lo + (float) u / 0x7fffffff * (hi - lo);
  return fminf (fmaxf (x, lo), hi);
}


typedef struct
{
  float (*fun) (float);
  const char *name;
} func1f_t;

typedef struct
{
  float (*fun) (float, float);
  const char *name;
} func2f_t;


#define _(X) [AVRTEST_##X] = { X ## f, #X },
static const func1f_t func1f[] =
  {
    _(sin) _(asin) _(sinh) _(asinh)
    _(cos) _(acos) _(cosh) _(acosh)
    _(tan) _(atan) _(tanh) _(atanh)
    _(exp) _(log)  _(sqrt) _(cbrt)
    _(trunc) _(ceil) _(floor) _(round) _(rint)
    _(log2) _(log10) _(fabs)
    _(exp2)
  };
#undef _

static float
absdifff (float x, float y)
{
  return fabsf (x - y);
}

#define _(X) [AVRTEST_##X - AVRTEST_EMUL_2args] = { X ## f, #X },
static const func2f_t func2f[] =
  {
    _(pow)  _(atan2) _(hypot) _(fdim)
    _(fmod) _(absdiff)
  };
#undef _

static float
float_with_mpfr (float x, int fid, const char *name)
{
  float z = x;

#ifdef WITH_MPFR
  mpfr_set_default_prec (53);

  mpfr_t xx;
  mpfr_init (xx);
  mpfr_set_flt (xx, x, MPFR_RNDN);

  switch (fid)
    {
    case AVRTEST_exp10: mpfr_exp10 (xx, xx, MPFR_RNDN); break;
#if AT_MPFR_VERSION >= 4020
    case AVRTEST_sinpi: mpfr_sinpi (xx, xx, MPFR_RNDN); break;
    case AVRTEST_cospi: mpfr_cospi (xx, xx, MPFR_RNDN); break;
    case AVRTEST_tanpi: mpfr_tanpi (xx, xx, MPFR_RNDN); break;
    case AVRTEST_exp2m1: mpfr_exp2m1 (xx, xx, MPFR_RNDN); break;
#endif
#if AT_MPFR_VERSION >= 2010
    case AVRTEST_expm1: mpfr_expm1 (xx, xx, MPFR_RNDN); break;
#endif // MPFR >= 4.2
    default:
      leave (LEAVE_IEEE32, "misc function %d %sf not supported by MPFR %s\n",
             fid, name, MPFR_VERSION_STRING);
    }

  z = mpfr_get_flt (xx, MPFR_RNDN);
  log_add ("%sf(" PRIF ") = " PRIF "", name, x,x, z,z);

  mpfr_clear (xx);
#else // WITH_MPFR
  leave (LEAVE_IEEE32, "%sf failed: %sf requires MPFR", name, name);
#endif // WITH_MPFR

  return z;
}

static bool
is_nonfinitef (float x, int bits)
{
  return isinf (x) || isnan (x) || fabsf (x) >= ldexpf (1, bits);
}

static void
emul_float_misc (uint8_t fid)
{
  switch (fid)
    {
    default:
      leave (LEAVE_USAGE, "unknown IEEE single misc function %u\n", fid);

    case AVRTEST_ldexp:
      {
        float x = get_reg_float (22);
        int y = (int) get_reg_s16 (20);
        float z = ldexpf (x, y);
        log_add ("ldexpf(" PRIF ", %d) = " PRIF "", x,x, y, z,z);
        set_reg_float (22, z);
        break;
      }

    case AVRTEST_powi:
      {
        float x = get_reg_float (22);
        int y = (int) get_reg_s16 (20);
        float z = __builtin_powif (x, y);
        log_add ("powif(" PRIF ", %d) = " PRIF "", x,x, y, z,z);
        set_reg_float (22, z);
        break;
      }

    case AVRTEST_frexp:
      {
        float x = get_reg_float (22);
        uint16_t pex = get_reg_u16 (20);
        int ex;
        float z = frexpf (x, &ex);
        int16_t ex16 = (int16_t) ex;
        log_add ("frexpf(" PRIF ", 0x%04x) = " PRIF, x,x, pex, z,z);
        set_reg_float (22, z);
        set_mem_value (pex, 2, ex);
        log_add (", *0x%04x = %d", pex, (int) ex16);
        break;
      }

    case AVRTEST_modf:
      {
        float x = get_reg_float (22);
        uint16_t py = get_reg_u16 (20);
        float y;
        float z = modff (x, &y);
        log_add ("modff(" PRIF ", 0x%04x) = " PRIF, x,x, py, z,z);
        set_reg_float (22, z);
        set_ram_float (cpu_address (py, AR_RAM), y);
        log_add (", *0x%04x = " PRIF, py, y,y);
        break;
      }

#define _(X)                                                \
      case AVRTEST_##X:                                     \
        {                                                   \
          float x = get_reg_float (22);                     \
          float z = float_with_mpfr (x, fid, #X);           \
          set_reg_float (22, z);                            \
          break;                                            \
        }

      _(exp10) _(sinpi) _(cospi) _(tanpi) _(expm1) _(exp2m1)
#undef _

    case AVRTEST_strto:
    case AVRTEST_pstrto:
      {
        char s_float[100], *tail;
        const uint16_t addr = get_reg_u16 (24);
        const uint16_t pend = get_reg_u16 (22);

        read_string (s_float, addr, fid == AVRTEST_pstrto, sizeof(s_float) - 1);
        const float f = strtof (s_float, &tail);
        const size_t n_chars = tail - s_float;
        const char *name = "strto";
        log_add (" %sf 0x%04x, 0x%04x:\"%s\" -> " PRIF, name, addr, pend,
                 s_float, f, f);
        if (*tail)
          {
            log_add (", pend+=%d", (int) n_chars);
            log_add (", *pend=0x%x", *tail);
            if (isprint (*tail))
              log_add ("='%c'", *tail);
          }
        set_reg_float (22, f);

        if (pend)
          {
            uint16_t end = addr + n_chars;
            set_mem_value (pend, 2, end);
            log_add (", *0x%x=0x%x", pend, end);
          }
        break;
      } // strtof

    case AVRTEST_u32to:
      {
        uint32_t u32 = get_reg_u32 (22);
        float z = (float) u32;
        log_add ("utof(%u=0x%x) = " PRIF, (unsigned) u32, (unsigned) u32, z,z);
        set_reg_float (22, z);
        break;
      }
    case AVRTEST_s32to:
      {
        int32_t s32 = get_reg_s32 (22);
        float z = (float) s32;
        log_add ("stof(%d=0x%x) = " PRIF, (signed) s32, (signed) s32, z,z);
        set_reg_float (22, z);
        break;
      }

    case AVRTEST_u64to:
      {
        uint64_t u64 = get_reg_u64 (18);
        float z = (float) u64;
        log_add ("u64tof(%" PRIu64 "=0x%" PRIx64 ") = " PRIF, u64, u64, z,z);
        set_reg_float (22, z);
        break;
      }
    case AVRTEST_s64to:
      {
        int64_t s64 = get_reg_s64 (18);
        float z = (float) s64;
        log_add ("s64tof(%" PRId64 "=0x%" PRIx64 ") = " PRIF, s64, s64, z,z);
        set_reg_float (22, z);
        break;
      }

    case AVRTEST_lrint:
    case AVRTEST_lround:
      {
        const char *name = fid == AVRTEST_lrint ? "lrint" : "lround";
        float x = get_reg_float (22);
        int32_t s32 = is_nonfinitef (x, 31)
          ? INT32_MIN
          : (int32_t) (fid == AVRTEST_lrint ? lrintf (x) : lroundf (x));
        log_add ("%sf(" PRIF ") = %" PRId32, name, x,x, s32);
        set_reg_value (22, 4, s32);
        break;
      }
    case AVRTEST_llrint:
    case AVRTEST_llround:
      {
        const char *name = fid == AVRTEST_llrint ? "llrint" : "llround";
        float x = get_reg_float (22);
        int64_t s64 = is_nonfinitef (x, 63)
          ? INT64_MIN
          : (int64_t) (fid == AVRTEST_llrint ? llrintf (x) : llroundf (x));
        log_add ("%sf(" PRIF ") = %" PRId64, name, x,x, s64);
        set_reg_value (18, 8, s64);
        break;
      }

    case AVRTEST_cmp:
      {
        float x = get_reg_float (22);
        float y = get_reg_float (18);
        int8_t z = 0?0
          : x < y  ? -1
          : x > y  ? +1
          : x == y ? 0
          : -128;
        log_add ("cmpf(" PRIF ", " PRIF ") = %d", x,x, y,y, (signed) z);
        set_reg_value (24, 1, z);
        break;
      }
    } // switch
}

static void
emul_float2 (uint8_t fid)
{
  float x = get_reg_float (22);
  float y = get_reg_float (18);
  float z = 0;
  const char *name = "???";

  switch (fid)
    {
    case AVRTEST_mul: name = "mul"; z = x * y; break;
    case AVRTEST_div: name = "div"; z = x / y; break;
    case AVRTEST_add: name = "add"; z = x + y; break;
    case AVRTEST_sub: name = "sub"; z = x - y; break;
    case AVRTEST_prand: name = "prand"; z = get_fprand (x, y); break;
    case AVRTEST_ulp: name = "ulp";
      {
        avr_float_t ax = get_reg_avr_float (22);
        avr_float_t ay = get_reg_avr_float (18);
        z = get_fulp (& ax, & ay);
        break;
      }
    case AVRTEST_fmax: name = "fmax";
      {
        // Sloppy host: Do fmaxf (+/-0, +/+0) by hand.
        uint32_t ux = get_reg_u32 (22);
        uint32_t uy = get_reg_u32 (18);
        if (((ux | uy) << 1) == 0)
          {
            ux = ux < uy ? ux : uy;
            z = ux == 0 ? +0.0f : -0.0f;
          }
        else
          z = fmaxf (x, y);
        break;
      }
    case AVRTEST_fmin: name = "fmin";
      {
        // Sloppy host: Do fminf (+/-0, +/+0) by hand.
        uint32_t ux = get_reg_u32 (22);
        uint32_t uy = get_reg_u32 (18);
        if (((ux | uy) << 1) == 0)
          {
            ux = ux > uy ? ux : uy;
            z = ux == 0 ? +0.0f : -0.0f;
          }
        else
          z = fminf (x, y);
        break;
      }
    default:
      fid -= AVRTEST_EMUL_2args;
      if (fid >= ARRAY_SIZE (func2f) || ! func2f[fid].fun)
        leave (LEAVE_FATAL, "unexpected func2f %u", fid + AVRTEST_EMUL_2args);
      z = func2f[fid].fun (x, y);
      name = func2f[fid].name;
      break;
    }

  log_add ("emulate %sf(" PRIF ", " PRIF ") = " PRIF "", name, x,x, y,y, z,z);

  set_reg_float (22, z);
}

// Emulate IEEE single functions like avrtest_sinf and avrtest_mulf.
void sys_emul_float (uint8_t fid)
{
  if (fid >= AVRTEST_EMUL_sentinel)
    leave (LEAVE_USAGE, "unknown IEEE single emulate function %u\n", fid);

  if (fid >= AVRTEST_EMUL_misc)
    {
      emul_float_misc (fid);
      return;
    }

  if (fid >= AVRTEST_EMUL_2args)
    {
      emul_float2 (fid);
      return;
    }

  if (fid >= ARRAY_SIZE (func1f) || ! func1f[fid].fun)
    leave (LEAVE_FATAL, "unexpected func1 %u", fid);

  float x = get_reg_float (22);
  float z = func1f[fid].fun (x);
  log_add ("emulate %sf(" PRIF ") = " PRIF "", func1f[fid].name, x,x, z,z);

  set_reg_float (22, z);
}


static void
sys_misc_fxtof (uint8_t fid)
{
  // avrtest.h requires <stdfix.h> in order to make sure that types
  // like _Accum are available and can be used in syscall prototypes.
  // The conditional makes sure that avrtest.h works with C++ for example.
  if (fid == AVRTEST_MISC_nofxtof)
    leave (LEAVE_USAGE, "include <stdfix.h> prior to \"avrtest.h\" before"
           " using fixed-point to/from float conversions");

  bool sign = 0;
  int size = 0;
  int fbit = 0;
  bool fxtof = 0;
  const char *name = "???";

  switch (fid)
    {
#define CASE_FX(id, s, sz, fb)                                  \
      case AVRTEST_MISC_##id##tof:                              \
        sign = s; size = sz; fbit = fb; name = #id; fxtof = 1;  \
        break;                                                  \
      case AVRTEST_MISC_fto##id:                                \
        sign = s; size = sz; fbit = fb; name = #id; fxtof = 0;  \
        break

      CASE_FX (r,   1, 2, 15);
      CASE_FX (k,   1, 4, 15);
      CASE_FX (hr,  1, 1,  7);
      CASE_FX (hk,  1, 2,  7);
      CASE_FX (ur,  0, 2, 16);
      CASE_FX (uk,  0, 4, 16);
      CASE_FX (uhr, 0, 1,  8);
      CASE_FX (uhk, 0, 2,  8);
#undef CASE_FX
    }

  int regno = size <= 2 ? 24 : 22;
  int ndigs = 3 + fbit / log2 (10);

  if (fxtof)
    {
      byte *p = cpu_address (regno, AR_REG);
      unsigned val = 0;
      for (int n = size; n; )
        val = (val << 8) | p[--n];

      float f = val;
      if (sign)
        {
          unsigned smask = 1u << (8 * size - 1);
          if (val & smask)
            {
              val |= -smask;
              f = (signed) val;
            }
        }

      f = ldexpf (f, -fbit);
      set_reg_float (22, f);

      log_add (" %stof(0x%0*x) = %.*f", name, 2 * size, val, ndigs, f);
    }
  else
    {
      // float -> fixed
      const float f = get_reg_float (22);
      float v = ldexpf (f, fbit);
      int64_t v64 = v < 0 ? v - 0.5f : v + 0.5f;

      const int64_t mask = (1ull << (8 * size)) - 1;
      const int64_t ma = mask >> sign;
      const int64_t mi = sign ? -ma - 1 : 0;
      if (v64 < mi) v64 = mi;
      if (v64 > ma) v64 = ma;

      unsigned val = v64 & mask;

      set_reg_value (regno, size, v64);

      log_add (" fto%s(%.*f) = 0x%0*x", name, ndigs, f, 2 * size, val);
    }
}

#endif // NO_FEMUL


// Emulating IEEE double functions.

#if __SIZEOF_DOUBLE__ == 8
typedef double host_double_t;
#   define HOST_DOUBLE
#   define DOUBLE_MANT_DIG __DBL_MANT_DIG__
#   define DOUBLE_MAX_EXP  __DBL_MAX_EXP__
#   define PRID "%e=%.13a"
#   define PRIL ""
#   define DNAME(X) X
#   define LDNAME(X) X##d
#elif __SIZEOF_LONG_DOUBLE__ == 8
typedef long double host_double_t;
#   define HOST_LONG_DOUBLE
#   define DOUBLE_MANT_DIG __LDBL_MANT_DIG__
#   define DOUBLE_MAX_EXP  __LDBL_MAX_EXP__
#   define PRID "%Le=%.13La"
#   define PRIL "L"
#   define DNAME(X) X##l
#   define LDNAME(X) X##ld
#else
#define NO_DEMUL "host has no 64-bit IEEE double"
#endif

#if !defined NO_DEMUL && DOUBLE_MANT_DIG != 53
#define NO_DEMUL "host IEEE double mantissa != 53 bits"
#endif

#if !defined NO_DEMUL && DOUBLE_MAX_EXP != 1024
#define NO_DEMUL "host IEEE double max exponent != 1024"
#endif

#if !defined NO_DEMUL                                   \
  && defined __FLOAT_WORD_ORDER__                       \
  && defined __ORDER_LITTLE_ENDIAN__                    \
  && __FLOAT_WORD_ORDER__ != __ORDER_BIG_ENDIAN__       \
  && __FLOAT_WORD_ORDER__ != __ORDER_LITTLE_ENDIAN__
#define NO_DEMUL "host IEEE double is not little endian"
#endif


#if defined NO_DEMUL
void sys_emul_double (uint8_t fid)
{
  log_add ("not supported: %s", NO_DEMUL);
  leave (LEAVE_IEEE64, "IEEE double emulation failed: %s", NO_DEMUL);
}

#else // double emulation is supported

static INLINE host_double_t
swap_double (host_double_t d)
{
#if __FLOAT_WORD_ORDER__ == __ORDER_BIG_ENDIAN__
  host_double_t s = d;
  const uint8_t *ps = (const uint8_t*) &s;
  uint8_t *pd = (uint8_t*) &d;
  pd[0] = ps[7];
  pd[1] = ps[6];
  pd[2] = ps[5];
  pd[3] = ps[4];
  pd[4] = ps[3];
  pd[5] = ps[2];
  pd[6] = ps[1];
  pd[7] = ps[0];
#endif

  return d;
}

static host_double_t
get_reg_double (int regno)
{
  host_double_t d;
  memcpy (&d, cpu_address (regno, AR_REG), sizeof (host_double_t));
  return swap_double (d);
}

static void
set_reg_double (int regno, host_double_t d)
{
  d = swap_double (d);
  memcpy (cpu_address (regno, AR_REG), &d, sizeof (host_double_t));
}

static UNUSED host_double_t
get_ram_double (const byte *cpu_addr)
{
  host_double_t d;
  memcpy (&d, cpu_addr, sizeof (host_double_t));
  return swap_double (d);
}

static UNUSED void
set_ram_double (byte *cpu_addr, host_double_t d)
{
  d = swap_double (d);
  memcpy (cpu_addr, &d, sizeof (host_double_t));
}

static avr_float_t
get_reg_avr_double (int regno)
{
  uint64_t rval;
  memcpy (&rval, cpu_address (regno, AR_REG), sizeof (rval));
  return decode_avr_double (rval);
}

/* Error of X in units of ULPs (unit in the last place / unit of least
   precision).  Y is the reference / assumed correct value.  */

static host_double_t
get_dulp (const avr_float_t *x, const avr_float_t *y)
{
  int iulp = is_special_ulp (x, y);
  if (iulp >= 0)
    return iulp;
  const uint64_t msb = (uint64_t) 1 << 63;
  uint64_t ix = x->bits;
  uint64_t iy = y->bits;
  if (ix & msb) ix = msb - ix;
  if (iy & msb) iy = msb - iy;
  return (host_double_t) ((int64_t) ix - (int64_t) iy);
}

static host_double_t
get_dprand (host_double_t lo, host_double_t hi)
{
  uint64_t u1 = get_next_prand();
  uint64_t u2 = get_next_prand();
  uint64_t mask = UINT64_MAX >> 1;
  uint64_t u = (u1 | (u2 << 31)) & mask;
  host_double_t x = lo + (host_double_t) u / mask * (hi - lo);
  if (x > hi) x = hi;
  if (x < lo) x = lo;
  return x;
}

typedef struct
{
  host_double_t (*fun) (host_double_t);
  const char *name;
} func1l_t;

typedef struct
{
  host_double_t (*fun) (host_double_t, host_double_t);
  const char *name;
} func2l_t;


#if defined HOST_DOUBLE
#define _(X) [AVRTEST_##X] = { X, #X },
#elif defined HOST_LONG_DOUBLE
#define _(X) [AVRTEST_##X] = { X ## l, #X },
#endif
static const func1l_t func1l[] =
  {
    _(sin) _(asin) _(sinh) _(asinh)
    _(cos) _(acos) _(cosh) _(acosh)
    _(tan) _(atan) _(tanh) _(atanh)
    _(exp) _(log)  _(sqrt) _(cbrt)
    _(trunc) _(ceil) _(floor) _(round) _(rint)
    _(log2) _(log10) _(fabs)
    _(exp2)
  };
#undef _

#if defined HOST_DOUBLE
#define _(X) [AVRTEST_##X - AVRTEST_EMUL_2args] = { X, #X },
#elif defined HOST_LONG_DOUBLE
#define _(X) [AVRTEST_##X - AVRTEST_EMUL_2args] = { X ## l, #X },
#endif

static host_double_t
DNAME(absdiff) (host_double_t x, host_double_t y)
{
  return DNAME(fabs) (x - y);
}

static const func2l_t func2l[] =
  {
    _(pow)  _(atan2) _(hypot) _(fdim)
    _(fmod) _(absdiff)
  };
#undef _

static void
emul_double2 (uint8_t fid)
{
  host_double_t x = get_reg_double (18);
  host_double_t y = get_reg_double (10);
  host_double_t z = 0;
  const char *name = "???";

  switch (fid)
    {
    case AVRTEST_mul: name = "mul"; z = x * y; break;
    case AVRTEST_div: name = "div"; z = x / y; break;
    case AVRTEST_add: name = "add"; z = x + y; break;
    case AVRTEST_sub: name = "sub"; z = x - y; break;
    case AVRTEST_prand: name = "prand"; z = get_dprand (x, y); break;
    case AVRTEST_ulp: name = "ulp";
      {
        avr_float_t ax = get_reg_avr_double (18);
        avr_float_t ay = get_reg_avr_double (10);
        z = get_dulp (& ax, & ay);
        break;
      }
    case AVRTEST_fmax: name = "fmax";
      {
        // Sloppy host: Do fmaxl (+/-0, +/+0) by hand.
        uint64_t ux = get_reg_u64 (18);
        uint64_t uy = get_reg_u64 (10);
        if (((ux | uy) << 1) == 0)
          {
            ux = ux < uy ? ux : uy;
            z = ux == 0 ? +0.0 : -0.0;
          }
        else
          z = DNAME(fmax) (x, y);
        break;
      }
    case AVRTEST_fmin: name = "fmin";
      {
        // Sloppy host: Do fminl (+/-0, +/+0) by hand.
        uint64_t ux = get_reg_u64 (18);
        uint64_t uy = get_reg_u64 (10);
        if (((ux | uy) << 1) == 0)
          {
            ux = ux > uy ? ux : uy;
            z = ux == 0 ? +0.0 : -0.0;
          }
        else
          z = DNAME(fmin) (x, y);
        break;
      }
    default:
      fid -= AVRTEST_EMUL_2args;
      if (fid >= ARRAY_SIZE (func2l) || ! func2l[fid].fun)
        leave (LEAVE_FATAL, "unexpected func2l %u", fid + AVRTEST_EMUL_2args);
      z = func2l[fid].fun (x, y);
      name = func2l[fid].name;
      break;
    }

  log_add ("emulate %sl(" PRID ", " PRID ") = " PRID, name, x,x, y,y, z,z);

  set_reg_double (18, z);
}

static host_double_t
double_with_mpfr (host_double_t x, int fid, const char *name)
{
  host_double_t z = x;

#ifdef WITH_MPFR
  mpfr_set_default_prec (53);

  mpfr_t xx;
  mpfr_init (xx);
  LDNAME(mpfr_set_) (xx, x, MPFR_RNDN);

  switch (fid)
    {
    case AVRTEST_exp10: mpfr_exp10 (xx, xx, MPFR_RNDN); break;
#if AT_MPFR_VERSION >= 4020
    case AVRTEST_sinpi: mpfr_sinpi (xx, xx, MPFR_RNDN); break;
    case AVRTEST_cospi: mpfr_cospi (xx, xx, MPFR_RNDN); break;
    case AVRTEST_tanpi: mpfr_tanpi (xx, xx, MPFR_RNDN); break;
    case AVRTEST_exp2m1: mpfr_exp2m1 (xx, xx, MPFR_RNDN); break;
#endif
#if AT_MPFR_VERSION >= 2010
    case AVRTEST_expm1: mpfr_expm1 (xx, xx, MPFR_RNDN); break;
#endif // MPFR >= 4.2
    default:
      leave (LEAVE_IEEE64, "misc function %d %sl not supported by MPFR %s\n",
             fid, name, MPFR_VERSION_STRING);
    }

  z = LDNAME(mpfr_get_) (xx, MPFR_RNDN); // d / ld
  log_add ("%sl(" PRID ") = " PRID "", name, x,x, z,z);

  mpfr_clear (xx);
#else // WITH_MPFR
  leave (LEAVE_IEEE64, "%sl failed: %sl requires MPFR", name, name);
#endif // WITH_MPFR

  return z;
}

static bool
is_nonfinitel (host_double_t x, int bits)
{
  return isinf (x) || isnan (x) || DNAME(fabs) (x) >= DNAME(ldexp) (1, bits);
}

static void
emul_double_misc (uint8_t fid)
{
  switch (fid)
    {
    default:
      leave (LEAVE_USAGE, "unknown IEEE double misc function %u\n", fid);

    case AVRTEST_ldexp:
      {
        host_double_t x = get_reg_double (18);
        int y = get_reg_s16 (16);
        host_double_t z = -1;
        z = DNAME(ldexp) (x, y);
        log_add ("ldexpl(" PRID ", %d) = " PRID "", x,x, y, z,z);
        set_reg_double (18, z);
        break;
      }

    case AVRTEST_powi:
      {
        host_double_t x = get_reg_double (18);
        int y = get_reg_s16 (16);
        host_double_t z = -1;
        z = DNAME(__builtin_powi) (x, y);
        log_add ("powil(" PRID ", %d) = " PRID "", x,x, y, z,z);
        set_reg_double (18, z);
        break;
      }

    case AVRTEST_frexp:
      {
        host_double_t x = get_reg_double (18);
        uint16_t pex = get_reg_u16 (16);
        int ex;
        host_double_t z = DNAME(frexp) (x, &ex);
        int16_t ex16 = (int16_t) ex;
        log_add ("frexpl(" PRID ", 0x%04x) = " PRID, x,x, pex, z,z);
        set_reg_double (18, z);
        set_mem_value (pex, 2, ex16);
        log_add (", *0x%04x = %d", pex, (int) ex16);
        break;
      }

    case AVRTEST_modf:
      {
        host_double_t x = get_reg_double (18);
        uint16_t py = get_reg_u16 (16);
        host_double_t y;
        host_double_t z = DNAME(modf) (x, &y);
        log_add ("modfl(" PRID ", 0x%04x) = " PRID, x,x, py, z,z);
        set_reg_double (18, z);
        set_ram_double (cpu_address (py, AR_RAM), y);
        log_add (", *0x%04x = " PRID, py, y,y);
        break;
      }

#define _(X)                                                \
      case AVRTEST_##X:                                     \
        {                                                   \
          host_double_t x = get_reg_double (18);            \
          host_double_t z = double_with_mpfr (x, fid, #X);  \
          set_reg_double (18, z);                           \
          break;                                            \
        }

      _(exp10) _(sinpi) _(cospi) _(tanpi) _(expm1) _(exp2m1)
#undef _

    case AVRTEST_strto:
    case AVRTEST_pstrto:
      {
        char s_float[100], *tail;
        const uint16_t addr = get_reg_u16 (24);
        const uint16_t pend = get_reg_u16 (22);

        read_string (s_float, addr, fid == AVRTEST_pstrto, sizeof(s_float) - 1);
        const host_double_t f = LDNAME(strto) (s_float, &tail);
        const size_t n_chars = tail - s_float;
        const char *name = "strto";
        log_add (" %sld 0x%04x, 0x%04x:\"%s\" -> " PRID, name, addr, pend,
                 s_float, f, f);
        if (*tail)
          {
            log_add (", pend+=%d", (int) n_chars);
            log_add (", *pend=0x%x", *tail);
            if (isprint (*tail))
              log_add ("='%c'", *tail);
          }
        set_reg_double (18, f);

        if (pend)
          {
            uint16_t end = addr + n_chars;
            set_mem_value (pend, 2, end);
            log_add (", *0x%x=0x%x", pend, end);
          }
        break;
      } // strtold

    case AVRTEST_lrint:
    case AVRTEST_lround:
      {
        const char *name = fid == AVRTEST_lrint ? "lrint" : "lround";
        host_double_t x = get_reg_double (18);
        int32_t s32 = is_nonfinitel (x, 31)
          ? INT32_MIN
          : (int32_t) (fid == AVRTEST_lrint
                       ? DNAME(lrint) (x)
                       : DNAME(lround) (x));
        log_add ("%sl(" PRID ") = %" PRId32, name, x,x, s32);
        set_reg_value (22, 4, s32);
        break;
      }
    case AVRTEST_llrint:
    case AVRTEST_llround:
      {
        const char *name = fid == AVRTEST_llrint ? "llrint" : "llround";
        host_double_t x = get_reg_double (18);
        int64_t s64 = is_nonfinitel (x, 63)
          ? INT64_MIN
          : (int64_t) (fid == AVRTEST_llrint
                       ? DNAME(llrint) (x)
                       : DNAME(llround) (x));
        log_add ("%sl(" PRID ") = %" PRId64, name, x,x, s64);
        set_reg_value (18, 8, s64);
        break;
      }

    case AVRTEST_cmp:
      {
        host_double_t x = get_reg_double (18);
        host_double_t y = get_reg_double (10);
        int8_t z = 0?0
          : x < y  ? -1
          : x > y  ? +1
          : x == y ? 0
          : -128;
        log_add ("cmpl(" PRID ", " PRID ") = %d", x,x, y,y, (signed) z);
        set_reg_value (24, 1, z);
        break;
      }

    case AVRTEST_u32to:
      {
        uint32_t u32 = get_reg_u32 (22);
        host_double_t z = (host_double_t) u32;
        log_add ("u32tol(%" PRIu32 "=0x%" PRIx32 ") = " PRID, u32, u32, z,z);
        set_reg_double (18, z);
        break;
      }
    case AVRTEST_s32to:
      {
        int32_t s32 = get_reg_s32 (22);
        host_double_t z = (host_double_t) s32;
        log_add ("s32tol(%" PRId32 "=0x%" PRIx32 ") = " PRID, s32, s32, z,z);
        set_reg_double (18, z);
        break;
      }

    case AVRTEST_u64to:
      {
        uint64_t u64 = get_reg_u64 (18);
        host_double_t z = (host_double_t) u64;
        log_add ("u64tol(%" PRIu64 "=0x%" PRIx64 ") = " PRID, u64, u64, z,z);
        set_reg_double (18, z);
        break;
      }
    case AVRTEST_s64to:
      {
        int64_t s64 = get_reg_s64 (18);
        host_double_t z = (host_double_t) s64;
        log_add ("s64tol(%" PRId64 "=0x%" PRIx64 ") = " PRID, s64, s64, z,z);
        set_reg_double (18, z);
        break;
      }
    } // switch
}

// Emulate IEEE double functions like avrtest_sin and avrtest_mul.
void sys_emul_double (uint8_t fid)
{
  if (fid >= AVRTEST_EMUL_sentinel)
    leave (LEAVE_USAGE, "unknown IEEE double emulate function %u\n", fid);

  if (fid >= AVRTEST_EMUL_misc)
    {
      emul_double_misc (fid);
      return;
    }

  if (fid >= AVRTEST_EMUL_2args)
    {
      emul_double2 (fid);
      return;
    }

  if (fid >= ARRAY_SIZE (func1l) || ! func1l[fid].fun)
    leave (LEAVE_FATAL, "unexpected func1l %u", fid);

  host_double_t x = get_reg_double (18);
  host_double_t z = func1l[fid].fun (x);
  log_add ("emulate %sl(" PRID ") = " PRID, func1l[fid].name, x,x, z,z);

  set_reg_double (18, z);
}
#endif // NO_DEMUL

#if !defined(NO_FEMUL) && !defined(NO_DEMUL)
static void
sys_misc_ltof (void)
{
  host_double_t d = get_reg_double (18);
  float f = (float) d;
  set_reg_float (22, f);

  log_add (" ltof " PRID " = " PRIF, d,d, f,f);
}

static void
sys_misc_ftol (void)
{
  float f = get_reg_float (22);
  host_double_t d = (long double) f;
  set_reg_double (18, d);

  log_add (" ltof " PRIF " = " PRID, f,f, d,d);
}
#else // to !NO_FEMUL && !NO_DEMUL
static void
sys_misc_ltof (void)
{
#ifdef NO_FEMUL
  log_add ("not supported: ltof: %s", NO_FEMUL);
  leave (LEAVE_IEEE32, "ltof failed: %s", NO_FEMUL);
#else
  log_add ("not supported: ltof: %s", NO_DEMUL);
  leave (LEAVE_IEEE64, "ltof failed: %s", NO_DEMUL);
#endif
}
static void
sys_misc_ftol (void)
{
#ifdef NO_FEMUL
  log_add ("not supported: ftol: %s", NO_FEMUL);
  leave (LEAVE_IEEE32, "ftol failed: %s", NO_FEMUL);
#else
  log_add ("not supported: ftol: %s", NO_DEMUL);
  leave (LEAVE_IEEE64, "ftol failed: %s", NO_DEMUL);
#endif
}
#endif // !NO_FEMUL && !NO_DEMUL

#if defined(__SIZEOF_INT128__)
__extension__ typedef unsigned __int128 u128_t;

static uint64_t
emul_fx64sat (u128_t a, bool sbit, bool sign, int bits)
{
  const u128_t mask = (u128_t) 1 << (bits - 1);
  if (sbit)
    {
      const u128_t smax = mask - 1;
      const u128_t smin = mask;
      return sign
        ? a >= smin ? -smin : -a
        : a >= smax ? +smax : +a;
    }
  else
    {
      const u128_t umax = 2 * mask - 1;
      return a >= umax ? umax : a;
    }
}

static uint64_t
emul_fx64mul (u128_t a, u128_t b, int bits, bool sbit, int fbit)
{
  bool result_sign = 0;
  if (sbit)
    {
      const u128_t mask = (u128_t) 1 << (bits - 1);
      const bool sign_a = a & mask;
      const bool sign_b = b & mask;
      if (sign_a) a = -(a | -mask);
      if (sign_b) b = -(b | -mask);
      result_sign = sign_a ^ sign_b;
    }
  u128_t res = a * b;
  u128_t half_ulp = (u128_t) 1 << (fbit - 1);
  return emul_fx64sat ((res + half_ulp) >> fbit, sbit, result_sign, bits);
}

static uint64_t
emul_fx64div (u128_t a, u128_t b, int bits, bool sbit, int fbit)
{
  const u128_t mask = (u128_t) 1 << (bits - 1);
  bool result_sign = 0;
  if (sbit)
    {
      const bool sign_a = a & mask;
      const bool sign_b = b & mask;
      if (sign_a) a = -(a | -mask);
      if (sign_b) b = -(b | -mask);
      result_sign = sign_a ^ sign_b;
    }
  if (b == 0)
    return sbit ? mask - 1 : 2 * mask - 1;

  const int prec = 2;
  u128_t res;
  if (bits + fbit + prec <= 128)
    {
      res = (a << (fbit + prec)) / b + (1u << (prec - 1));
      res >>= prec;
    }
  else
    res = (a << fbit) / b;
  return emul_fx64sat (res, sbit, result_sign, bits);
}
#else
#define NO_FX64EMUL "host has no 128-bit integer"
#endif // NO_FX64EMUL

// Saturate unsigned value A and apply SIGN.

static uint64_t
emul_fxsat (uint64_t a, bool sbit, bool sign, int bits)
{
  const uint64_t mask = (uint64_t) 1 << (bits - 1);
  if (sbit)
    {
      const uint64_t smax = mask - 1;
      const uint64_t smin = mask;
      return sign
        ? a >= smin ? -smin : -a
        : a >= smax ? +smax : +a;
    }
  else
    {
      const uint64_t umax = 2 * mask - 1;
      return a >= umax ? umax : a;
    }
}

static uint64_t
emul_fxmul (uint64_t a, uint64_t b, int bits, bool sbit, int fbit)
{
  bool result_sign = 0;
  if (sbit)
    {
      const uint64_t mask = (uint64_t) 1 << (bits - 1);
      const bool sign_a = a & mask;
      const bool sign_b = b & mask;
      if (sign_a) a = -(a | -mask);
      if (sign_b) b = -(b | -mask);
      result_sign = sign_a ^ sign_b;
    }
  uint64_t res = a * b;
  uint64_t half_ulp = (uint64_t) 1 << (fbit - 1);
  return emul_fxsat ((res + half_ulp) >> fbit, sbit, result_sign, bits);
}

static uint64_t
emul_fxdiv (uint64_t a, uint64_t b, int bits, bool sbit, int fbit)
{
  const uint64_t mask = (uint64_t) 1 << (bits - 1);
  bool result_sign = 0;
  if (sbit)
    {
      const bool sign_a = a & mask;
      const bool sign_b = b & mask;
      if (sign_a) a = -(a | -mask);
      if (sign_b) b = -(b | -mask);
      result_sign = sign_a ^ sign_b;
    }
  if (b == 0)
    return sbit ? mask - 1 : 2 * mask - 1;

  const int prec = 2;
  uint64_t res;
  if (bits + fbit + prec <= 64)
    {
      res = (a << (fbit + prec)) / b + (1u << (prec - 1));
      res >>= prec;
    }
  else
    res = (a << fbit) / b;
  return emul_fxsat (res, sbit, result_sign, bits);
}


static void
sys_misc_strto (int size, bool unsigned_p, bool flash_p, const char *name)
{
  char s_int[100], *tail;
  const uint16_t addr = get_reg_u16 (24);
  const uint16_t pend = get_reg_u16 (22);
  const int base = (int) get_reg_s16 (20);

  read_string (s_int, addr, flash_p, sizeof(s_int) - 1);

  log_add (" %s 0x%04x, 0x%0*x, %d: \"%s\" -> ", name, addr,
           pend ? 4 : 0, pend, base, s_int);

  uint64_t uval = 0;
  if (size == 8 && unsigned_p)
    {
      uval = (uint64_t) strtoull (s_int, &tail, base);
      log_add ("%" PRIu64 " = 0x%016" PRIx64, uval,uval);
    }
  else if (size == 8 && ! unsigned_p)
    {
      int64_t val = (int64_t) strtoll (s_int, &tail, base);
      log_add ("%" PRIi64, val);
      uval = (uint64_t) val;
    }
  else if (size == 4 && unsigned_p)
    {
      uint32_t val = (uint32_t) strtoul (s_int, &tail, base);
      log_add ("%" PRIu32 " = 0x%08" PRIx32, val,val);
      uval = val;
    }
  else if (size == 4 && ! unsigned_p)
    {
      int32_t val = (int32_t) strtol (s_int, &tail, base);
      log_add ("%" PRIi32, val);
      uval = (uint64_t) val;
    }

  const size_t n_chars = tail - s_int;
  if (*tail)
    {
      log_add (", pend+=%d", (int) n_chars);
      log_add (", *pend=0x%x", *tail);
      if (isprint (*tail))
        log_add ("='%c'", *tail);
    }

  set_reg_value (26 - size, size, uval);

  if (pend)
    {
      uint16_t end = addr + n_chars;
      set_mem_value (pend, 2, end);
      log_add (", *0x%x=0x%x", pend, end);
    }
}


static void
sys_misc_fxop (int what)
{
  const char *name = "<unknown>";
  bool is_div = false;
  bool is_mul = false;
  bool sbit = 0;
  int ibit = 0;
  int fbit = 0;

#define CASE_FX(OP, K, S, IBIT, FBIT)   \
  AVRTEST_MISC_##OP##K:                 \
    is_##OP = true;                     \
    sbit = S;                           \
    ibit = IBIT;                        \
    fbit = FBIT;                        \
    name = #OP;                         \
    break

  switch (what)
    {
    default:
      leave (LEAVE_FATAL, "syscall 21 todo: fxop R26=%d", what);

    case AVRTEST_MISC_nofxemul:
      leave (LEAVE_USAGE, "include <stdfix.h> prior to \"avrtest.h\" before"
             " using fixed-point arithmetic emulation");

    case CASE_FX (mul, hk,  1, 8, 7);
    case CASE_FX (mul, uhk, 0, 8, 8);
    case CASE_FX (mul, k,   1, 16, 15);
    case CASE_FX (mul, uk,  0, 16, 16);
    case CASE_FX (mul, hr,  1, 0, 7);
    case CASE_FX (mul, uhr, 0, 0, 8);
    case CASE_FX (mul, r,   1, 0, 15);
    case CASE_FX (mul, ur,  0, 0, 16);
    case CASE_FX (mul, lr,  1, 0, 31);
    case CASE_FX (mul, ulr, 0, 0, 32);
    case CASE_FX (mul, lk,   1, 32, 31);
    case CASE_FX (mul, ulk,  0, 32, 32);
    case CASE_FX (mul, llk,  1, 16, 47);
    case CASE_FX (mul, ullk, 0, 16, 48);
    case CASE_FX (mul, llr,  1, 0, 63);
    case CASE_FX (mul, ullr, 0, 0, 64);

    case CASE_FX (div, hk,  1, 8, 7);
    case CASE_FX (div, uhk, 0, 8, 8);
    case CASE_FX (div, k,   1, 16, 15);
    case CASE_FX (div, uk,  0, 16, 16);
    case CASE_FX (div, hr,  1, 0, 7);
    case CASE_FX (div, uhr, 0, 0, 8);
    case CASE_FX (div, r,   1, 0, 15);
    case CASE_FX (div, ur,  0, 0, 16);
    case CASE_FX (div, lr,  1, 0, 31);
    case CASE_FX (div, ulr, 0, 0, 32);
    case CASE_FX (div, lk,   1, 32, 31);
    case CASE_FX (div, ulk,  0, 32, 32);
    case CASE_FX (div, llk,  1, 16, 47);
    case CASE_FX (div, ullk, 0, 16, 48);
    case CASE_FX (div, llr,  1, 0, 63);
    case CASE_FX (div, ullr, 0, 0, 64);
    }
#undef CASE_FX

  const int bits = sbit + ibit + fbit;

#ifdef NO_FX64EMUL
  if (bits > 32)
    {
      log_add ("not supported: %s", NO_FX64EMUL);
      leave (LEAVE_FX64, "%d-bit fixed-point emulation failed: %s",
             bits, NO_FX64EMUL);
    }
#endif // NO_FX64EMUL

  uint64_t op0 = 0;
  uint64_t op1 = 0;
  uint64_t res = 0;
  switch (bits)
    {
    default:
      leave (LEAVE_FATAL, "syscall 21 todo: fxop args for bits=%d", bits);
    case 8:
      op0 = get_reg_u8 (24);
      op1 = get_reg_u8 (22);
      break;
    case 16:
      op0 = get_reg_u16 (24);
      op1 = get_reg_u16 (22);
      break;
    case 32:
      op0 = get_reg_u32 (22);
      op1 = get_reg_u32 (18);
      break;
    case 64:
      op0 = get_reg_u64 (18);
      op1 = get_reg_u64 (10);
      break;
    }

  log_add (" emulate fx%s %s%d.%d", name, sbit ? "s" : "", ibit, fbit);

  if (is_mul && bits <= 32)
    res = emul_fxmul (op0, op1, bits, sbit, fbit);
  else if (is_div && bits <= 32)
    res = emul_fxdiv (op0, op1, bits, sbit, fbit);
#if !defined (NO_FX64EMUL)
  else if (is_mul && bits == 64)
    res = emul_fx64mul (op0, op1, bits, sbit, fbit);
  else if (is_div && bits == 64)
    res = emul_fx64div (op0, op1, bits, sbit, fbit);
#endif
  else
    leave (LEAVE_FATAL, "syscall 21 todo: fxop for bits=%d", bits);

  switch (bits)
    {
    default:
      leave (LEAVE_FATAL, "syscall 21 todo: fxop result for bits=%d", bits);
    case 8:
      set_reg_value (24, 1, res);
      break;
    case 16:
      set_reg_value (24, 2, res);
      break;
    case 32:
      set_reg_value (22, 4, res);
      break;
    case 64:
      set_reg_value (18, 8, res);
      break;
    }
}


enum { FMT_char, FMT_int, FMT_float, FMT_string, FMT_fract, FMT_none };

typedef struct
{
  // Passed down: arg pointer.
  unsigned argp;
  // Passed down: stream.
  FILE *fout;
  // Passed down: target string
  uint16_t astr;
  int sizeof_double, sizeof_ldouble;
  // Name of the C function.
  const char *name;
  // fprintf, otherwise sprintf.
  bool file_p;

  // A FMT enum from above.
  int kind;
  // Length of flag + width + precision.
  int n_prefix;
  // Length of the entire format (without leading '%').
  int n_fmt;
  // Format char.
  char c_fmt;
  bool is_flash;
  bool is_half;
  bool is_long;
  bool is_longlong;
  bool is_d64;
  // Printf return value.
  int ret_length;
  // From snprintf, 0xffff for sprintf.
  int n_lim;
} printf_info_t;

// When fmt0 points to a printf format string, then fill *pi accordingly.
// Return 0 or the length of the entire format string.
static int
maybe_consume_format (printf_info_t *pi, const char *fmt0)
{
  const char *fmt = fmt0;
  pi->kind = FMT_none;

  // Consume optional flag char.
  fmt += !! strchr ("0 +-#", *fmt);

  // Consume optional width.
  for (int off = 1; strchr ("0123456789" + off, *fmt); ++fmt)
    off = 0;

  // Consume optional precision
  if (*fmt == '.')
    for (++fmt; strchr ("0123456789", *fmt); ++fmt)
      {}

  pi->n_prefix = (int) (fmt - fmt0);

  // Optional length modifier.
  const bool is_D = *fmt == 'D';
  const bool is_L = *fmt == 'L';
  const bool is_h = *fmt == 'h';
  const bool is_l = *fmt == 'l' && fmt[1] != 'l';
  const bool is_ll = *fmt == 'l' && fmt[1] == 'l';

  // Do the mandatory format.

  // [long] double.
  const bool is_LlD = is_L || is_l || is_D;
  if (strchr ("aefgAEFG", fmt[is_LlD]))
    {
      pi->is_d64 = is_D;
      pi->is_longlong = is_L;
      pi->kind = FMT_float;
      pi->c_fmt = fmt[is_LlD];
      return pi->n_fmt = pi->n_prefix + 1 + is_LlD;
    }

  // fract / accum.
  int oo = is_h + is_l + 2 * is_ll;
  if (strchr ("krKR", fmt[oo]))
    {
      pi->is_half = is_h;
      pi->is_long = is_l;
      pi->is_longlong = is_ll;
      pi->kind = FMT_fract;
      pi->c_fmt = fmt[oo];
      return pi->n_fmt = pi->n_prefix + 1 + oo;
    }

  pi->c_fmt = fmt[is_l + 2 * is_ll];
  pi->is_long = is_l;
  pi->is_longlong = is_ll;

  if (strchr ("diouxX", pi->c_fmt))
    {
      pi->kind = FMT_int;
      return pi->n_fmt = pi->n_prefix + 1 + is_l + 2 * is_ll;
    }

  if (! is_l && ! is_ll
      && strchr ("sScp", pi->c_fmt))
    {
      pi->kind = 0?0
        : pi->c_fmt == 'c' ? FMT_char
        : pi->c_fmt == 'p' ? FMT_int
        : FMT_string;
      pi->is_flash = pi->c_fmt == 'S';
      return pi->n_fmt = pi->n_prefix + 1;
    }

  return 0;
}

// Print one argument with the host's fmt, and advance pi->ret_length.
static void
print_1arg (printf_info_t *pi, const char *fmt, ...)
{
  int n;
  va_list args;
  if (pi->file_p)
    {
      va_start (args, fmt);
      n = vfprintf (pi->fout, fmt, args);
      va_end (args);
    }
  else // print to string
    {
      va_start (args, fmt);
      n = vsnprintf (NULL, 0, fmt, args);
      va_end (args);

      const int rem = pi->n_lim - pi->ret_length;
      if (rem > 0)
        {
          // C99 demands to always write a terminal \0, so we need n + 1
          // since vsnprintf above returned the length without the final \0.
          const int n_chars = rem < n + 1 ? rem : n + 1;

          if (cpu.flash_in_ram.yes
              && pi->astr + n_chars > (int) cpu.flash_in_ram.ram_base)
            leave (LEAVE_SYSARG, "%s writing to read-only area at 0x%x",
                   pi->name, cpu.flash_in_ram.ram_base);
          else if (pi->astr + n_chars > 0x10000)
            leave (LEAVE_SYSARG, "%s writing past 0xffff", pi->name);

          char *hstr = (char*) cpu_address (pi->astr, AR_RAM);

          va_start (args, fmt);
          vsnprintf (hstr, n_chars, fmt, args);
          va_end (args);

          pi->astr += n_chars - 1;
        }
    }

  pi->ret_length += n;
}

// Print the emulated va_arg() according to the host ABI.  Use the appropriate
// portion of afmt as part of the format string.  Advance pi->argp accordingly.
static void
consume_arg (printf_info_t *pi, const char *afmt)
{
  char hfmt[30];
  const int hlen = (int) sizeof (hfmt) - 1;
  if (pi->n_prefix >= hlen - 5)
    leave (LEAVE_SYSARG,
           "%s format overflow: \"%%%.*s...\"", pi->name, hlen - 5, afmt);

  if (pi->kind == FMT_string)
    {
      const uint16_t astr = (uint16_t) get_ram_value (pi->argp, 2);
      pi->argp += 2;
      const int ar = pi->is_flash && !is_tiny ? AR_FLASH : AR_RAM;
      const char *hstr = (const char*) cpu_address (astr, ar);
      sprintf (hfmt, "%%%.*ss", pi->n_prefix, afmt);
      print_1arg (pi, hfmt, hstr);
    }
  else if (pi->kind == FMT_char)
    {
      const int c = (int16_t) get_ram_value (pi->argp, 2);
      pi->argp += 2;
      sprintf (hfmt, "%%%.*sc", pi->n_prefix, afmt);
      print_1arg (pi, hfmt, c);
    }
  else if (pi->kind == FMT_int)
    {
      const bool is_signed = !! strchr ("di", pi->c_fmt);
      const int size = pi->is_longlong ? 8 : pi->is_long ? 4 : 2;
      const uint64_t v8 = get_ram_value (pi->argp, size);
      pi->argp += size;
      if (size <= 4 && is_signed)
        {
          sprintf (hfmt, "%%%.*s%c", pi->n_prefix, afmt, pi->c_fmt);
          int i = size == 2 ? (int)(int16_t) v8 : (int)(int32_t) v8;
          print_1arg (pi, hfmt, i);
        }
      else if (size <= 4 && ! is_signed)
        {
          sprintf (hfmt, "%%%.*s%c", pi->n_prefix, afmt, pi->c_fmt);
          print_1arg (pi, hfmt, (unsigned) v8);
        }
      else // size = 8
        {
          sprintf (hfmt, "%%%.*sll%c", pi->n_prefix, afmt, pi->c_fmt);
          if (is_signed)
            print_1arg (pi, hfmt, (long long)(int64_t) v8);
          else
            print_1arg (pi, hfmt, (unsigned long long) v8);
        }
    }
  else if (pi->kind == FMT_float)
    {
      const int size = 0?0
        : pi->is_d64 ? 8
        : pi->is_longlong ? pi->sizeof_ldouble
        : pi->sizeof_double;
      if (size == 4)
        {
#ifdef NO_FEMUL
          leave (LEAVE_IEEE32,
                 "%s IEEE single emulation failed: %s", pi->name, NO_FEMUL);
#else
          const float f = get_ram_float (cpu_address (pi->argp, AR_RAM));
          sprintf (hfmt, "%%%.*s%c", pi->n_prefix, afmt, pi->c_fmt);
          print_1arg (pi, hfmt, f);
#endif // Have IEEE single?
        }
      else
        {
#ifdef NO_DEMUL
          leave (LEAVE_IEEE64,
                 "%s IEEE double emulation failed: %s", pi->name, NO_DEMUL);
#else
          const byte *caddr = cpu_address (pi->argp, AR_RAM);
          const host_double_t d = get_ram_double (caddr);
          sprintf (hfmt, "%%%.*s%s%c", pi->n_prefix, afmt, PRIL, pi->c_fmt);
          print_1arg (pi, hfmt, d);
#endif // Have IEEE double?
        }
      pi->argp += size;
    }
  else if (pi->kind == FMT_fract)
    {
#ifdef NO_DEMUL
      leave (LEAVE_IEEE64, "%s IEEE double emulation for fixed-point"
             " print '%c' failed: %s", pi->name, pi->c_fmt, NO_DEMUL);
#else
      static const int n_accu[] = { 2, 4, 8, 8 };
      static const int n_frac[] = { 1, 2, 4, 8 };
      static const int f_accu[] = { 8, 16, 32, 48 };
      static const int f_frac[] = { 8, 16, 32, 64 };
      const bool is_accum = !! strchr ("kK", pi->c_fmt);
      const bool is_signed = !! strchr ("kr", pi->c_fmt);
      const bool none = !pi->is_half && !pi->is_long && !pi->is_longlong;
      const int idx = none + 2 * pi->is_long + 3 * pi->is_longlong;
      const int size = is_accum ? n_accu[idx] : n_frac[idx];
      const int fbit = (is_accum ? f_accu[idx] : f_frac[idx]) - is_signed;

      uint64_t val = get_ram_value (pi->argp, size);
      pi->argp += size;
      host_double_t d =
        ! is_signed ? (host_double_t) val
        : size == 1 ? (host_double_t) (int8_t) val
        : size == 2 ? (host_double_t) (int16_t) val
        : size == 4 ? (host_double_t) (int32_t) val
        :             (host_double_t) (int64_t) val;
      d = DNAME(ldexp) (d, -fbit);
      sprintf (hfmt, "%%%.*s%s%c", pi->n_prefix, afmt, PRIL, 'f');
      print_1arg (pi, hfmt, d);
#endif // Have IEEE double?
    }
  else
    leave (LEAVE_FATAL, "%s todo: [fmt: %%%.*s]", pi->name, pi->n_fmt, afmt);
}

static void
sys_misc_printf (int what, const char *name, bool file_p, int abi)
{
  const bool flash_p = abi >= 3;
  const int float_abi = abi % 3;
  const uint16_t r_fmt = get_reg_u16 (22);
  printf_info_t pi;
  pi.name = name;
  pi.argp = get_reg_u16 (20);
  pi.file_p = file_p;
  pi.sizeof_double = float_abi == 2 ? 8 : 4;
  pi.sizeof_ldouble = float_abi == 0 ? 4 : 8;
  pi.ret_length = 0;
  const int ar = flash_p && !is_tiny ? AR_FLASH : AR_RAM;
  const char *fmt = (const char*) cpu_address (r_fmt, ar);

  if (file_p)
    {
      const uint8_t r_ctx = get_reg_u8 (24);
      if (r_ctx != 1 && r_ctx != 2)
        leave (LEAVE_SYSARG, "avrtest_%s: stream must be stdout or stderr",
               pi.name);
      pi.fout = r_ctx == 1
        ? program.f_stdout ? program.f_stdout : stdout
        : program.f_stderr ? program.f_stderr : stderr;
      log_add (" emulate %s %s", pi.name, r_ctx == 1 ? "stdout" : "stderr");
    }
  else
    {
      pi.n_lim = get_reg_u16 (30);
      pi.astr = get_reg_u16 (24);
      log_add (" emulate %s str@%04x", pi.name, pi.astr);
      if (pi.n_lim != 0xffff) // snprintf?
        log_add (" len=%d", pi.n_lim);
    }

  log_add (" argp@%04x fmt@%04x=\"", pi.argp, r_fmt);
  // Do fmt by hand to print `\n` as "\n" etc.
  for (const char *f = fmt; *f != '\0'; ++f)
    switch (*f)
      {
      default: log_add ("%c", *f); break;
      case '\r': log_add ("\\r"); break;
      case '\n': log_add ("\\n"); break;
      case '\t': log_add ("\\t"); break;
      case '\v': log_add ("\\v"); break;
      case '"': log_add ("\\\""); break;
      }
  log_add ("\" d%dld%d", 8 * pi.sizeof_double, 8 * pi.sizeof_ldouble);

  // Transpose the target's format string to the host's.

  const char *per;
  while ((per = strchr (fmt, '%')))
    {
      const ptrdiff_t len = per - fmt + (per[1] == '%');
      print_1arg (&pi, "%.*s", (int) len, fmt);
      // Position fmt after the % / %%.
      fmt += len + 1;
      if (per[1] != '%'
          && maybe_consume_format (&pi, fmt))
        {
          consume_arg (&pi, fmt);
          fmt += pi.n_fmt;
        }
      else if (per[1] != '%')
        leave (LEAVE_SYSARG, "avrtest_%s bad format: %%%.12s", pi.name, fmt);
    } // while

  // No % found.
  print_1arg (&pi, "%s", fmt);

  set_reg_value (24, 2, pi.ret_length);
}


void sys_misc_emul (uint8_t what)
{
  // abi is a 2:3 mixed radix value.
  // $0 = float abi: 0=32,32, 1=32,64, 2=64,64
  // $1 = Is this a _P variant that reads fmt from program memory?
  const int abi = (what - AVRTEST_MISC_vfprintf) % 6;
  const bool flash_p = abi >= 3;

  switch (what)
    {
    case AVRTEST_MISC_nofxtof:
    case AVRTEST_MISC_rtof:   case AVRTEST_MISC_urtof:
    case AVRTEST_MISC_ktof:   case AVRTEST_MISC_uktof:
    case AVRTEST_MISC_hrtof:  case AVRTEST_MISC_uhrtof:
    case AVRTEST_MISC_hktof:  case AVRTEST_MISC_uhktof:

    case AVRTEST_MISC_ftor:   case AVRTEST_MISC_ftour:
    case AVRTEST_MISC_ftok:   case AVRTEST_MISC_ftouk:
    case AVRTEST_MISC_ftohr:  case AVRTEST_MISC_ftouhr:
    case AVRTEST_MISC_ftohk:  case AVRTEST_MISC_ftouhk:
      sys_misc_fxtof (what);
      break;

    case AVRTEST_MISC_mulu32:
    case AVRTEST_MISC_divu32:
    case AVRTEST_MISC_modu32:
      sys_misc_u32 (what);
      break;

    case AVRTEST_MISC_muls32:
    case AVRTEST_MISC_divs32:
    case AVRTEST_MISC_mods32:
      sys_misc_s32 (what);
      break;

    case AVRTEST_MISC_mulu64:
    case AVRTEST_MISC_divu64:
    case AVRTEST_MISC_modu64:
      sys_misc_u64 (what);
      break;

    case AVRTEST_MISC_muls64:
    case AVRTEST_MISC_divs64:
    case AVRTEST_MISC_mods64:
      sys_misc_s64 (what);
      break;

    case AVRTEST_MISC_strtol:    sys_misc_strto (4, 0, 0, "strtol"); break;
    case AVRTEST_MISC_strtoul:   sys_misc_strto (4, 1, 0, "strtoul"); break;
    case AVRTEST_MISC_pstrtol:   sys_misc_strto (4, 0, 1, "pstrtol"); break;
    case AVRTEST_MISC_pstrtoul:  sys_misc_strto (4, 1, 1, "pstrtoul"); break;
    case AVRTEST_MISC_strtoll:    sys_misc_strto (8, 0, 0, "strtoll"); break;
    case AVRTEST_MISC_strtoull:   sys_misc_strto (8, 1, 0, "strtoull"); break;
    case AVRTEST_MISC_pstrtoll:   sys_misc_strto (8, 0, 1, "pstrtoll"); break;
    case AVRTEST_MISC_pstrtoull:  sys_misc_strto (8, 1, 1, "pstrtoull"); break;

    case AVRTEST_MISC_ltof:  sys_misc_ltof ();   break;
    case AVRTEST_MISC_ftol:  sys_misc_ftol ();   break;

    case AVRTEST_MISC_nofxemul:
    case AVRTEST_MISC_mulhk:  case AVRTEST_MISC_muluhk:
    case AVRTEST_MISC_mulk:   case AVRTEST_MISC_muluk:
    case AVRTEST_MISC_mullk:  case AVRTEST_MISC_mululk:
    case AVRTEST_MISC_mulllk: case AVRTEST_MISC_mulullk:
    case AVRTEST_MISC_mulhr:  case AVRTEST_MISC_muluhr:
    case AVRTEST_MISC_mulr:   case AVRTEST_MISC_mulur:
    case AVRTEST_MISC_mullr:  case AVRTEST_MISC_mululr:
    case AVRTEST_MISC_mulllr: case AVRTEST_MISC_mulullr:
    case AVRTEST_MISC_divhk:  case AVRTEST_MISC_divuhk:
    case AVRTEST_MISC_divk:   case AVRTEST_MISC_divuk:
    case AVRTEST_MISC_divlk:  case AVRTEST_MISC_divulk:
    case AVRTEST_MISC_divllk: case AVRTEST_MISC_divullk:
    case AVRTEST_MISC_divhr:  case AVRTEST_MISC_divuhr:
    case AVRTEST_MISC_divr:   case AVRTEST_MISC_divur:
    case AVRTEST_MISC_divlr:  case AVRTEST_MISC_divulr:
    case AVRTEST_MISC_divllr: case AVRTEST_MISC_divullr:
      sys_misc_fxop (what);
      break;

    case AVRTEST_MISC_vfprintf:
    case AVRTEST_MISC_vfprintf + 1:
    case AVRTEST_MISC_vfprintf + 2:
    case AVRTEST_MISC_vfprintf + 3:
    case AVRTEST_MISC_vfprintf + 4:
    case AVRTEST_MISC_vfprintf + 5:
      sys_misc_printf (what, flash_p ? "vfprintf_P" : "vfprintf", 1, abi);
      break;
    case AVRTEST_MISC_vsnprintf:
    case AVRTEST_MISC_vsnprintf + 1:
    case AVRTEST_MISC_vsnprintf + 2:
    case AVRTEST_MISC_vsnprintf + 3:
    case AVRTEST_MISC_vsnprintf + 4:
    case AVRTEST_MISC_vsnprintf + 5:
      {
        const char *name = get_reg_u16 (30) == 0xffff
          ? flash_p ? "vsprintf_P" : "vsprintf"
          : flash_p ? "vsnprintf_P" : "vsnprintf";
        sys_misc_printf (what, name, 0, abi);
      }
      break;

    case AVRTEST_MISC_can_float:
#ifdef NO_FEMUL
      set_reg_value (24, 2, 0);
#else
      set_reg_value (24, 2, 1);
#endif
      break;

    case AVRTEST_MISC_can_double:
#ifdef NO_DEMUL
      set_reg_value (24, 2, 0);
#else
      set_reg_value (24, 2, 1);
#endif
      break;

    case AVRTEST_MISC_can_int128:
#if defined(__SIZEOF_INT128__)
      set_reg_value (24, 2, 1);
#else
      set_reg_value (24, 2, 0);
#endif
      break;

    case AVRTEST_MISC_can_mpfr:
#ifdef WITH_MPFR
      set_reg_value (24, 2, AT_MPFR_VERSION);
#else
      set_reg_value (24, 2, 0);
#endif
      break;

    default:
      leave (LEAVE_FATAL, "syscall 21 misc R26=%d not implemented", what);
    }
}


// Magic values from avr-libc::stdio.h

#define AVRLIBC_SEEK_SET 0
#define AVRLIBC_SEEK_CUR 1
#define AVRLIBC_SEEK_END 2

#define AVRLIBC_EOF (-1)

// Handles for special streams, e.g. to fflush() them.
#define N_STD_FILES 3
#define HANDLE_stdin  (-1)
#define HANDLE_stdout (-2)
#define HANDLE_stderr (-3)

#define AT "@"

#define FIND_UNUSED_FILE 0x1234


typedef int8_t handle_t;

typedef struct
{
  handle_t handle;
  bool binary_p;
  bool std_file_p;
  FILE *file;
  char name[10];
} file_t;


static INLINE file_t*
find_file (int handle)
{
  static file_t files[8 + N_STD_FILES];
  static const int n_files = sizeof (files) / sizeof (*files);

  static bool files_initialized_p;
  if (!files_initialized_p)
    {
      files_initialized_p = true;
      for (int i = N_STD_FILES; i < n_files; i++)
        {
          files[i].handle = i + 1 - N_STD_FILES;
          sprintf (files[i].name, AT "%d", files[i].handle);
        }

#define STD_INIT(f) \
      files[-1 - HANDLE_##f] = (file_t) { HANDLE_##f, true, true, f, AT #f }
      STD_INIT (stdin);
      STD_INIT (stdout);
      STD_INIT (stderr);
#undef STD_INIT
    }

  if (handle > 0 && handle <= n_files - N_STD_FILES)
    {
      // Return an already initialized / opened handle.

      file_t *file = & files[handle - 1 + N_STD_FILES];
      if (!file->file)
        leave (LEAVE_HOSTIO, "file handle %s not open", file->name);
      if (file->handle != handle)
        leave (LEAVE_FATAL, "file %s handle %d should be %d",
               file->name, file->handle, handle);
      return file;
    }
  else if (-handle <= N_STD_FILES && handle < 0)
    {
      return & files[-1 - handle];
    }
  else if (handle == FIND_UNUSED_FILE)
    {
      // Search for an unused files[] slot.

      file_t *file = files + N_STD_FILES;
      for (int i = N_STD_FILES; i < n_files; i++, file++)
        {
          if (!file->file)
            {
              if (file->handle != i + 1 - N_STD_FILES)
                leave (LEAVE_FATAL, "file %s handle %d should be %d",
                       file->name, file->handle, i + 1 - N_STD_FILES);
              return file;
            }
        }
    }
  else
    {
      // We are called with an invalid handle.
      leave (LEAVE_HOSTIO, "file handle %d out of range", handle);
    }

  leave (LEAVE_HOSTIO, "ran out of %d file handles", n_files - N_STD_FILES);
}


// FILE* fopen (const char *s_path, const char *s_mode)
static dword
host_fopen (dword args)
{
  if (!options.do_sandbox)
    leave (LEAVE_USAGE, "file i/o requires option '-sbox SANDBOX'");

  word p_file = (word) args;
  word p_mode = (word) (args >> 16);

  char s_file[40];
  char s_mode[5];
  read_string (s_file, p_file, AR_RAM, sizeof (s_file));
  read_string (s_mode, p_mode, AR_RAM, sizeof (s_mode));
  log_add (" (%04x)->\"%s\" (%04x)->\"%s\"", p_file, s_file, p_mode, s_mode);
  if (strstr (s_file, ".."))
    leave (LEAVE_HOSTIO, "bad file name in syscall open: \"%s\"", s_file);

  file_t *file = find_file (FIND_UNUSED_FILE);
  char s_path[1 + strlen (fileio_sandbox) + strlen (s_file)];
  strcpy (s_path, fileio_sandbox);
  strcat (s_path, s_file);
  file->file = fopen (s_path, s_mode);
  if (!file->file)
    {
      log_add ("\n*** cannot fopen \"%s\"", s_path);
      if (options.do_verbose)
        {
          char msg[16 + strlen (s_path)];
          sprintf (msg, "file i/o: %s", s_path);
          perror (msg);
        }
      return 0;
    }
  log_add ("\n*** %s <- fopen \"%s\" for \"%s\"",
           file->name, s_path, s_mode);
  file->binary_p = !! strchr (s_mode, 'b');
  return 0xff & (dword) file->handle;
}


// int fclose (FILE*);
static dword host_fclose (dword args)
{
  handle_t handle = (handle_t) args;
  file_t *file = find_file (handle);
  log_add (" %s", file->name);

  if (handle > 0)
    {
      fclose (file->file);
      file->file = NULL;
    }

  return 0;
}


// int fputc (char /* sic! */ c , FILE*);
// "char c" because that is what avr-libc's FDEV_SETUP_STREAM
// specifies for the put function.
static dword host_fputc (dword args)
{
  handle_t handle = (handle_t) (args >> 8);
  file_t *file = find_file (handle);

  byte c = (byte) args;
  if (!file->binary_p && c == '\r')
    return 0;

  log_add (" %s <- %02x", file->name, c);
  int r = fputc ((char) c, file->file);
  return r == EOF ? (0xffff & AVRLIBC_EOF) : (0xff & r);
}


// int fgetc (FILE*);
static dword host_fgetc (dword args)
{
  file_t *file = find_file ((handle_t) args);
  log_add (" %s", file->name);
  int c = fgetc (file->file);

  if (c == EOF)
    log_add (" -> EOF");
  else
    log_add (" -> %02x", (byte) c);

  return 0xffff & (c == EOF ? AVRLIBC_EOF : (0xff & c));
}


// int feof (FILE*);
static dword host_feof (dword args)
{
  file_t *file = find_file ((handle_t) args);
  log_add (" %s", file->name);
  int c = feof (file->file);
  log_add (" -> %d", c);
  return !!c;
}


// void clearerr (FILE*);
static dword host_clearerr (dword args)
{
  file_t *file = find_file ((handle_t) args);
  log_add (" %s", file->name);
  clearerr (file->file);
  return 0;
}


// int fflush (FILE*);
static dword host_fflush (dword args)
{
  int r = EOF;
  handle_t handle = (handle_t) args;

  if (0 == handle)
    {
      log_add (" %s", AT "all");
      r = fflush (NULL);
    }
  else
    {
      file_t *file = find_file (handle);
      log_add (" %s", file->name);
      r = fflush (file->file);
    }

  return r == EOF ? (0xffff & AVRLIBC_EOF) : 0;
}


typedef struct
{
  int wo;
  const char *text;
} avrlibc_stdio_seek_t;


// int fseek (FILE*, long pos, int whence);
static dword host_fseek (dword args)
{
  static const avrlibc_stdio_seek_t avrlibc_seek[] =
    {
      // Magic 0, 1, 2 are from avr-libc::stdio.h.
      [AVRLIBC_SEEK_SET] = { SEEK_SET, "SEEK_SET" },
      [AVRLIBC_SEEK_CUR] = { SEEK_CUR, "SEEK_CUR" },
      [AVRLIBC_SEEK_END] = { SEEK_END, "SEEK_END" },
    };

  word pargs = (word) args;
  handle_t hnd = (handle_t) get_mem_value (pargs, & lay_1);
  long pos     = get_mem_value (pargs + 1, & lay_4);
  byte wo      = get_mem_value (pargs + 5, & lay_1);

  file_t *file = find_file (hnd);

  log_add (" %s (pos)->%ld (whence)->%d=%s", file->name, pos, wo,
           wo <= 2 ? avrlibc_seek[wo].text : "?");

  if (wo > 2)
    leave (LEAVE_HOSTIO, "bad 3rd argument for fseek %s: %d", file->name, wo);

  if (hnd < 0)
    leave (LEAVE_HOSTIO, "cannot seek in %s", file->name);

  return 0xffff & fseek (file->file, (int32_t) pos, avrlibc_seek[wo].wo);
}


// size_t fread (void *ptr, size_t size, size_t nmemb, FILE *stream);
static dword host_fread (dword args)
{
  word pargs = (word) args;
  word ptr     = (word) get_mem_value (pargs + 0, & lay_2);
  size_t size  = (word) get_mem_value (pargs + 2, & lay_2);
  size_t nmemb = (word) get_mem_value (pargs + 4, & lay_2);
  handle_t hnd = (handle_t) get_mem_value (pargs + 6, & lay_1);

  file_t *file = find_file (hnd);

  log_add (" %s (ptr)->%04x (size)->%d (nmemb)->%d", file->name,
           ptr, (int) size, (int) nmemb);

  return fread (cpu_address (ptr, AR_RAM), size, nmemb, file->file);
}


// size_t fwrite (const void *ptr, size_t size, size_t nmemb, FILE *stream);
static dword host_fwrite (dword args)
{
  word pargs = (word) args;
  word ptr     = (word) get_mem_value (pargs + 0, & lay_2);
  size_t size  = (word) get_mem_value (pargs + 2, & lay_2);
  size_t nmemb = (word) get_mem_value (pargs + 4, & lay_2);
  handle_t hnd = (handle_t) get_mem_value (pargs + 6, & lay_1);

  file_t *file = find_file (hnd);

  log_add (" %s (ptr)->%04x (size)->%d (nmemb)->%d", file->name,
           ptr, (int) size, (int) nmemb);

  return fwrite (cpu_address (ptr, AR_RAM), size, nmemb, file->file);
}


/* The worker function for file i/o (syscall 26).  R24 is passed as WHAT
   and specifies what file i/o operation to perform.  R20 are the input
   arguments of that syscall.  If all arguments together fit into 4 bytes,
   then they are passed in R20.  Otherwise, the lower 2 bytes of R20
   hold the memory address where to find the arguments for the specified
   function.  */

dword
host_fileio (byte what, dword r20)
{
  static const struct
  {
    // The handler that takes care of what R24 tells us to perform.
    dword (*hnd)(dword);

    // The name of the C function and the number of bytes used from args.
    // Only used for logging.
    const char *label;
    int n_bytes;
  } host_hnd[] =
    {
#define HANDLER(n, f)   [AVRTEST_##f] = { host_##f, #f, n }
      HANDLER (4, fopen),
      HANDLER (1, fclose),
      HANDLER (1, fgetc),
      HANDLER (2, fputc),
      HANDLER (1, feof),
      HANDLER (1, clearerr),
      HANDLER (2, fseek),     // -> 6 bytes
      HANDLER (1, fflush),
      HANDLER (2, fread),     // -> 7 bytes
      HANDLER (2, fwrite),    // -> 7 bytes
#undef HANDLER
    };

  if (what >= sizeof (host_hnd) / sizeof (*host_hnd))
    leave (LEAVE_HOSTIO,
           "not implemented: syscall 26 file i/o handler (R24)->%d", what);

  if (is_avrtest_log)
    {
      int n_bytes = host_hnd[what].n_bytes;
      unsigned mask = (2u << (8 * n_bytes - 1)) - 1;
      log_add ("file i/o #%d=%s (args)->%0*x", what, host_hnd[what].label,
               2 * n_bytes, mask & r20);
    }

  return host_hnd[what].hnd (r20);
}
