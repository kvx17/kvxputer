#include "root/app/ram_profile.h"

#if defined(ENABLE_RAM_LOGGING)

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <cstring>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

void ramProfileLog(const char *stage) {
    // Default (8-bit capable) heap as reported by the Arduino layer.
    uint32_t freeHeap = ESP.getFreeHeap();
    uint32_t minFreeEver = ESP.getMinFreeHeap();

    // INTERNAL DRAM is the metric that matters for Wi-Fi/BLE init on boards
    // without PSRAM: free total and, crucially, the LARGEST CONTIGUOUS block.
    uint32_t internalFree = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    uint32_t internalLargest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);

    // DMA-capable internal block (some Wi-Fi/BLE buffers require this).
    uint32_t dmaLargest = heap_caps_get_largest_free_block(MALLOC_CAP_DMA);

    uint32_t psramFree = ESP.getFreePsram();

    Serial.printf(
        "[RAMLOG] t=%6lums stage=%-20s | heap free=%7u minEver=%7u | internal free=%7u "
        "largest=%7u dma=%7u | psram free=%8u\n",
        millis(),
        stage,
        freeHeap,
        minFreeEver,
        internalFree,
        internalLargest,
        dmaLargest,
        psramFree
    );
    Serial.flush();
}

namespace {
struct BigBlock {
    void *ptr;
    size_t size;
};
struct WalkCtx {
    BigBlock big[64];
    int nBig = 0;
    size_t usedTotal = 0, usedSmall = 0;
    int nSmall = 0;
};
// Runs under the heap lock: no printing or allocation here, only collect.
bool walkUsed(walker_heap_into_t, walker_block_info_t b, void *user) {
    WalkCtx *c = static_cast<WalkCtx *>(user);
    if (!b.used) return true;
    c->usedTotal += b.size;
    if (b.size < 1024) {
        c->usedSmall += b.size;
        c->nSmall++;
    } else if (c->nBig < 64) {
        c->big[c->nBig++] = {b.ptr, b.size};
    }
    return true;
}
} // namespace

void ramProfileDump(const char *stage) {
    ramProfileLog(stage);

    TaskStatus_t tasks[32];
    UBaseType_t nTasks = 0;
    if (uxTaskGetNumberOfTasks() <= 32) nTasks = uxTaskGetSystemState(tasks, 32, nullptr);
    for (UBaseType_t i = 0; i < nTasks; i++) {
        Serial.printf(
            "[RAMDUMP] task %-16s prio=%2u stackFree=%5u stack@%p\n",
            tasks[i].pcTaskName,
            (unsigned)tasks[i].uxCurrentPriority,
            (unsigned)tasks[i].usStackHighWaterMark,
            pxTaskGetStackStart(tasks[i].xHandle)
        );
    }

    static WalkCtx ctx; // ~0.5 KB; static so the dump itself does not need heap
    ctx = WalkCtx{};
    heap_caps_walk(MALLOC_CAP_INTERNAL, walkUsed, &ctx);
    for (int i = 0; i < ctx.nBig; i++) {
        const char *owner = "";
        for (UBaseType_t t = 0; t < nTasks; t++) {
            uint8_t *s = pxTaskGetStackStart(tasks[t].xHandle);
            uint8_t *b = static_cast<uint8_t *>(ctx.big[i].ptr);
            if (s >= b && s < b + ctx.big[i].size + 32) {
                owner = tasks[t].pcTaskName;
                break;
            }
        }
        Serial.printf("[RAMDUMP] used %6u @%p %s\n", (unsigned)ctx.big[i].size, ctx.big[i].ptr, owner);
    }
    Serial.printf(
        "[RAMDUMP] used total=%u, %d blocks <1KB = %u bytes, %d blocks >=1KB\n",
        (unsigned)ctx.usedTotal,
        ctx.nSmall,
        (unsigned)ctx.usedSmall,
        ctx.nBig
    );
    Serial.flush();
}

namespace {
struct SmallBlock {
    void *ptr;
    uint32_t size;
    uint8_t head[32]; // 8-byte light-poisoning header (0xABBA1234 + size), then user data
};
struct SmallCtx {
    SmallBlock out[32];
    int n = 0;
    int skip = 0; // small blocks already printed by earlier passes
    int seen = 0;
};
// Heap lock is held: copy only, print later.
bool walkSmall(walker_heap_into_t, walker_block_info_t b, void *user) {
    SmallCtx *c = static_cast<SmallCtx *>(user);
    if (!b.used || b.size >= 1024) return true;
    if (c->seen++ < c->skip) return true;
    if (c->n >= 32) return false;
    SmallBlock &o = c->out[c->n++];
    o.ptr = b.ptr;
    o.size = b.size;
    memcpy(o.head, b.ptr, b.size < sizeof(o.head) ? b.size : sizeof(o.head));
    return true;
}
} // namespace

void ramProfileDumpSmall() {
    static SmallCtx ctx; // ~1 KB static so the dump does not use the heap it measures
    int printed = 0;
    for (;;) {
        ctx.n = 0;
        ctx.seen = 0;
        ctx.skip = printed;
        heap_caps_walk(MALLOC_CAP_INTERNAL, walkSmall, &ctx);
        if (ctx.n == 0) break;
        for (int i = 0; i < ctx.n; i++) {
            const SmallBlock &o = ctx.out[i];
            const uint8_t *u = o.head + 8; // skip poisoning header
            uint32_t w0 = 0, w1 = 0;
            memcpy(&w0, u, 4);
            memcpy(&w1, u + 4, 4);
            char text[25];
            int len = 0;
            const int maxLen = o.size < 32 ? (int)o.size - 8 : 24;
            while (len < maxLen && u[len] >= 0x20 && u[len] < 0x7f) {
                text[len] = (char)u[len];
                len++;
            }
            text[len] = 0;
            Serial.printf(
                "[RAMSMALL] %4u %08x %08x '%s'\n", (unsigned)o.size, (unsigned)w0, (unsigned)w1, len >= 4 ? text : ""
            );
        }
        printed += ctx.n;
    }
    Serial.printf("[RAMSMALL] done, %d blocks\n", printed);
    Serial.flush();
}

#endif // ENABLE_RAM_LOGGING
