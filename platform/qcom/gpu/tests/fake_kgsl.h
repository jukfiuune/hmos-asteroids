#include <stdint.h>
#define FAKE_CHIP_ID 0x44010000u        // Adreno 810
#define FAKE_RAM_PAGES 2921131          // gives the phone's heap, 8973713408 bytes (its log, SHENG_ALLOC heap_size)
extern struct fake_kgsl_stats { long imports; int64_t imported_bytes; } fake_kgsl;  // dma-bufs mapped right now
