#include "athrill_jit_memory.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #condition); \
        abort(); \
    } \
} while (0)

enum {
    CHUNK_SIZE = 65536,
    THREADS = 4,
    SLOTS = 128,
    /* Four candidates, up to four bitmap words and one larger block. */
    STEP_LIMIT = 9
};

static unsigned char *allocate(size_t size)
{
    unsigned char *code = athrill_jit_memory_alloc(size);
    CHECK(code != NULL);
    CHECK((uintptr_t)code % 8 == 0);
    return code;
}

static void check_empty(void)
{
    AthrillJitMemoryStats stats = athrill_jit_memory_stats();
    CHECK(stats.chunks == 1);
    CHECK(stats.free_places == 1);
    CHECK(stats.mapped_bytes >= CHUNK_SIZE);
    CHECK(stats.mapped_bytes % CHUNK_SIZE == 0);
    CHECK(stats.max_steps <= STEP_LIMIT);
}

static void test_chunks(void)
{
    CHECK(athrill_jit_memory_alloc(SIZE_MAX) == NULL);
    CHECK(athrill_jit_memory_alloc(SIZE_MAX - CHUNK_SIZE) == NULL);
    unsigned char *first = allocate(48000);
    unsigned char *second = allocate(48000);
    CHECK(athrill_jit_memory_stats().mapped_bytes == 2 * CHUNK_SIZE);

    /* One chunk is less than 1.5 times the remaining live space. */
    athrill_jit_memory_free(first);
    CHECK(athrill_jit_memory_stats().chunks == 2);
    athrill_jit_memory_free(second);
    check_empty();

    unsigned char *large = allocate(CHUNK_SIZE + 1);
    CHECK(athrill_jit_memory_stats().mapped_bytes == 3 * CHUNK_SIZE);
    memset(large, 0x5a, CHUNK_SIZE + 1);
    athrill_jit_memory_free(large);
    check_empty();
    CHECK(athrill_jit_memory_stats().mapped_bytes == CHUNK_SIZE);

    /* Both small chunks are worth keeping while the large block is
     * live. Freeing it must also release one of those retained chunks. */
    first = allocate(48000);
    second = allocate(48000);
    large = allocate(250000);
    athrill_jit_memory_free(first);
    athrill_jit_memory_free(second);
    CHECK(athrill_jit_memory_stats().chunks == 3);
    athrill_jit_memory_free(large);
    check_empty();
    CHECK(athrill_jit_memory_stats().mapped_bytes == CHUNK_SIZE);

    /* Free the middle last to join both neighbours in one operation. */
    unsigned char *a = allocate(4000);
    unsigned char *b = allocate(4000);
    unsigned char *c = allocate(4000);
    athrill_jit_memory_free(a);
    athrill_jit_memory_free(c);
    athrill_jit_memory_free(b);
    check_empty();
}

static void test_search(void)
{
    enum { HOLES = 100000 };
    unsigned char **blocks = calloc(2 * HOLES, sizeof(*blocks));
    CHECK(blocks != NULL);

    /* The guards keep the larger hole separate from the rest. */
    unsigned char *right_guard = allocate(1);
    unsigned char *larger = allocate(80 - 2 * sizeof(size_t));
    uintptr_t larger_start = (uintptr_t)larger;
    unsigned char *left_guard = allocate(1);
    for (size_t i = 0; i < 2 * HOLES; ++i) {
        blocks[i] = allocate(1);
        *blocks[i] = (unsigned char)i;
    }
    athrill_jit_memory_free(larger);
    for (size_t i = 0; i < 2 * HOLES; i += 2) {
        athrill_jit_memory_free(blocks[i]);
    }
    AthrillJitMemoryStats before = athrill_jit_memory_stats();
    CHECK(before.free_places >= HOLES + 1);

    /* Each small hole is 64 bytes including its header. This request
     * needs 72 bytes, in the same class, so only the larger hole fits. */
    size_t request = 65 - 2 * sizeof(size_t);
    unsigned char *code = allocate(request);
    AthrillJitMemoryStats stats = athrill_jit_memory_stats();
    CHECK(stats.last_steps >= 5 && stats.last_steps <= STEP_LIMIT);
    CHECK(stats.chunks == before.chunks);
    CHECK((uintptr_t)code == larger_start);
    memset(code, 0xa5, request);
    athrill_jit_memory_free(code);

    for (size_t i = 1; i < 2 * HOLES; i += 2) {
        CHECK(*blocks[i] == (unsigned char)i);
        athrill_jit_memory_free(blocks[i]);
    }
    athrill_jit_memory_free(left_guard);
    athrill_jit_memory_free(right_guard);
    free(blocks);
    check_empty();
    printf("%d holes, %u search steps\n", HOLES, stats.last_steps);
}

/* The model tracks requested ranges across all workers. Its lock is
 * held only for the model update, so allocator calls can race. */
typedef struct {
    uintptr_t start;
    uintptr_t end;
} Range;

static Range ranges[THREADS * SLOTS];
static size_t range_count;
#ifdef _WIN32
static SRWLOCK model_lock = SRWLOCK_INIT;
#define LOCK_MODEL() AcquireSRWLockExclusive(&model_lock)
#define UNLOCK_MODEL() ReleaseSRWLockExclusive(&model_lock)
#else
static pthread_mutex_t model_lock = PTHREAD_MUTEX_INITIALIZER;
#define LOCK_MODEL() pthread_mutex_lock(&model_lock)
#define UNLOCK_MODEL() pthread_mutex_unlock(&model_lock)
#endif

static size_t range_index(uintptr_t start)
{
    size_t low = 0;
    size_t high = range_count;
    while (low < high) {
        size_t middle = (low + high) / 2;
        if (ranges[middle].start < start) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return low;
}

static void record_range(void *code, size_t size)
{
    uintptr_t start = (uintptr_t)code;
    uintptr_t end = start + size;
    CHECK(end > start);
    LOCK_MODEL();
    size_t index = range_index(start);
    CHECK(range_count < THREADS * SLOTS);
    CHECK(index == 0 || ranges[index - 1].end <= start);
    CHECK(index == range_count || end <= ranges[index].start);
    memmove(&ranges[index + 1], &ranges[index], (range_count - index) * sizeof(Range));
    ranges[index] = (Range){start, end};
    ++range_count;
    UNLOCK_MODEL();
}

static void forget_range(void *code)
{
    uintptr_t start = (uintptr_t)code;
    LOCK_MODEL();
    size_t index = range_index(start);
    CHECK(index < range_count && ranges[index].start == start);
    --range_count;
    memmove(&ranges[index], &ranges[index + 1], (range_count - index) * sizeof(Range));
    UNLOCK_MODEL();
}

typedef struct {
    unsigned char *code;
    size_t size;
    unsigned char fill;
} Allocation;

static uint32_t random_value(uint32_t *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

static void release(Allocation *allocation)
{
    for (size_t i = 0; i < allocation->size; ++i) {
        CHECK(allocation->code[i] == allocation->fill);
    }
    forget_range(allocation->code);
    athrill_jit_memory_free(allocation->code);
    allocation->code = NULL;
}

static void exercise(uint32_t seed)
{
    Allocation slots[SLOTS] = {0};
    for (unsigned i = 0; i < 20000; ++i) {
        Allocation *slot = &slots[random_value(&seed) % SLOTS];
        if (slot->code) {
            release(slot);
            continue;
        }
        uint32_t value = random_value(&seed);
        size_t limit = (value % 32 == 0) ? 2 * CHUNK_SIZE : 2048;
        slot->size = 1 + random_value(&seed) % limit;
        slot->fill = (unsigned char)(value >> 8);
        slot->code = allocate(slot->size);
        record_range(slot->code, slot->size);
        memset(slot->code, slot->fill, slot->size);
        athrill_jit_memory_protect(1);
    }
    for (unsigned i = 0; i < SLOTS; ++i) {
        if (slots[i].code) {
            release(&slots[i]);
        }
    }
}

#ifdef _WIN32
static DWORD WINAPI worker(void *arg)
{
    exercise(*(uint32_t *)arg);
    return 0;
}
#else
static void *worker(void *arg)
{
    exercise(*(uint32_t *)arg);
    return NULL;
}
#endif

static void test_threads(void)
{
    uint32_t seeds[THREADS] = {0x31415926, 0x27182818, 0x76543210, 0xabcdef01};
#ifdef _WIN32
    HANDLE threads[THREADS];
    for (unsigned i = 0; i < THREADS; ++i) {
        threads[i] = CreateThread(NULL, 0, worker, &seeds[i], 0, NULL);
        CHECK(threads[i] != NULL);
    }
    for (unsigned i = 0; i < THREADS; ++i) {
        CHECK(WaitForSingleObject(threads[i], INFINITE) == WAIT_OBJECT_0);
        CloseHandle(threads[i]);
    }
#else
    pthread_t threads[THREADS];
    for (unsigned i = 0; i < THREADS; ++i) {
        CHECK(pthread_create(&threads[i], NULL, worker, &seeds[i]) == 0);
    }
    for (unsigned i = 0; i < THREADS; ++i) {
        CHECK(pthread_join(threads[i], NULL) == 0);
    }
#endif
    CHECK(range_count == 0);
    check_empty();
}

int main(void)
{
    test_chunks();
    test_search();
    exercise(0x12345678);
    CHECK(range_count == 0);
    check_empty();
    test_threads();
    printf("Maximum search steps: %u\n", athrill_jit_memory_stats().max_steps);
    return 0;
}
