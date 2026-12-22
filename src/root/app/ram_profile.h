#ifndef __RAM_PROFILE_H__
#define __RAM_PROFILE_H__

// Usage: RAM_LOG("stage-name"); at each boot stage you want to measure.

#if defined(ENABLE_RAM_LOGGING)

// Logs, over Serial, the current heap/PSRAM state and elapsed time for a named
// boot stage. Focus is on INTERNAL DRAM (free + largest contiguous block),
// which is what Wi-Fi/BLE need and what gets exhausted on non-PSRAM boards.
void ramProfileLog(const char *stage);

#define RAM_LOG(stage) ramProfileLog(stage)

// RAM_LOG plus every task stack and each used internal heap block >= 1 KB.
void ramProfileDump(const char *stage);
#define RAM_DUMP(stage) ramProfileDump(stage)

// Every used internal block < 1 KB: size, first word (vtable/pointer) and a
// text preview, to find out who owns the small allocations.
void ramProfileDumpSmall();
#define RAM_DUMP_SMALL() ramProfileDumpSmall()

#else

#define RAM_LOG(stage) ((void)0)
#define RAM_DUMP(stage) ((void)0)
#define RAM_DUMP_SMALL() ((void)0)

#endif // ENABLE_RAM_LOGGING

#endif // __RAM_PROFILE_H__
