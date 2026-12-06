#include <stddef.h>
#include <stdint.h>

int64_t rain_native_crc32(int64_t seed, const uint8_t *data, uint32_t len) {
    uint32_t crc = ~(uint32_t)seed;
    for (uint32_t i = 0u; i < len; i++) {
        crc ^= (uint32_t)data[i];
        for (uint32_t b = 0u; b < 8u; b++) {
            uint32_t poly = ((crc & 1u) != 0u) ? 0xEDB88320u : 0u;
            crc = (crc >> 1u) ^ poly;
        }
    }
    return (int64_t)(~crc);
}

int64_t rain_native_fnv1a32(const uint8_t *data, uint32_t len) {
    uint32_t h = 0x811C9DC5u;
    for (uint32_t i = 0u; i < len; i++) {
        h ^= (uint32_t)data[i];
        h *= 0x01000193u;
    }
    return (int64_t)h;
}

int64_t rain_native_popcount(int64_t x) {
    uint64_t v = (uint64_t)x;
    int64_t count = 0;
    while (v != 0u) {
        count += (int64_t)(v & 1u);
        v >>= 1u;
    }
    return count;
}
