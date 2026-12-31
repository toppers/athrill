#include "athrill_jit_memory.h"

#include <stdint.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#include <sys/mman.h>
#endif

/* All machines in this process share the pool. The lock protects the
 * lists, the block headers and the accounting, including during unmap. */
#ifdef _WIN32
static SRWLOCK pool_lock = SRWLOCK_INIT;
#define LOCK_POOL() AcquireSRWLockExclusive(&pool_lock)
#define UNLOCK_POOL() ReleaseSRWLockExclusive(&pool_lock)
#else
static pthread_mutex_t pool_lock = PTHREAD_MUTEX_INITIALIZER;
#define LOCK_POOL() pthread_mutex_lock(&pool_lock)
#define UNLOCK_POOL() pthread_mutex_unlock(&pool_lock)
#endif

void athrill_jit_memory_protect(int executable)
{
#if defined(__APPLE__) && defined(__aarch64__)
    if (__builtin_available(macOS 11, *)) {
        pthread_jit_write_protect_np(executable);
    }
#else
    (void)executable;
#endif
}

static void *map_chunk(size_t bytes)
{
#ifdef _WIN32
    return VirtualAlloc(NULL, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
#else
    int flags = MAP_PRIVATE | MAP_ANONYMOUS;
    const int permissions = PROT_READ | PROT_WRITE | PROT_EXEC;
#if defined(__APPLE__) && defined(__aarch64__)
    flags |= MAP_JIT;
#endif
    void *base = mmap(NULL, bytes, permissions, flags, -1, 0);
#if defined(__APPLE__) && defined(__x86_64__) && defined(MAP_JIT)
    /* A hardened runtime can require MAP_JIT on Intel Macs. */
    if (base == MAP_FAILED) {
        base = mmap(NULL, bytes, permissions, flags | MAP_JIT, -1, 0);
    }
#endif
    return base == MAP_FAILED ? NULL : base;
#endif
}

static void unmap_chunk(void *base, size_t bytes)
{
#ifdef _WIN32
    (void)bytes;
    VirtualFree(base, 0, MEM_RELEASE);
#else
    munmap(base, bytes);
#endif
}

enum {
    CHUNK_SIZE = 64 * 1024,
    MIN_BLOCK = 64,
    FREE_BIT = 1,
    OWN_CLASS_LIMIT = 4,
    /* Four classes per doubling, starting at 64 bytes. */
    CLASS_COUNT = (sizeof(size_t) * 8 - 6) * 4,
    BITMAP_WORDS = (CLASS_COUNT + 63) / 64
};

/* Sizes include the header. A zero previous size marks the start of a
 * mapping. A zero size marks the end. Only free blocks use the links. */
typedef struct Block {
    size_t size;
    size_t previous_size;
} Block;

typedef struct {
    Block *next;
    Block *previous;
} FreeLinks;

static Block *free_lists[CLASS_COUNT];
static uint64_t occupied[BITMAP_WORDS];
static size_t total_bytes;
static size_t live_bytes;

#ifdef ATHRILL_JIT_MEMORY_TEST
static AthrillJitMemoryStats stats;
#define COUNT_STEP() (++stats.last_steps)

AthrillJitMemoryStats athrill_jit_memory_stats(void)
{
    LOCK_POOL();
    AthrillJitMemoryStats result = stats;
    UNLOCK_POOL();
    return result;
}
#else
#define COUNT_STEP() ((void)0)
#endif

static FreeLinks *links(Block *block)
{
    return (FreeLinks *)(block + 1);
}

static size_t block_size(const Block *block)
{
    return block->size & ~(size_t)FREE_BIT;
}

static Block *after(Block *block, size_t bytes)
{
    return (Block *)((unsigned char *)block + bytes);
}

/* Both bit scans take a nonzero argument. */
static unsigned highest_bit(size_t value)
{
#if defined(__GNUC__) || defined(__clang__)
    return 63U - (unsigned)__builtin_clzll(value);
#else
    unsigned bit = 0;
    while (value >>= 1) {
        ++bit;
    }
    return bit;
#endif
}

static unsigned lowest_bit(uint64_t value)
{
#if defined(__GNUC__) || defined(__clang__)
    return (unsigned)__builtin_ctzll(value);
#else
    unsigned bit = 0;
    while (!(value & 1)) {
        value >>= 1;
        ++bit;
    }
    return bit;
#endif
}

static unsigned size_class(size_t bytes)
{
    unsigned power = highest_bit(bytes);
    unsigned quarter = (unsigned)(bytes >> (power - 2)) & 3U;
    return (power - 6) * 4 + quarter;
}

static void insert_free(Block *block)
{
    unsigned index = size_class(block->size);
    Block *head = free_lists[index];
    block->size |= FREE_BIT;
    links(block)->previous = NULL;
    links(block)->next = head;
    if (head) {
        links(head)->previous = block;
    }
    free_lists[index] = block;
    occupied[index / 64] |= UINT64_C(1) << (index % 64);
#ifdef ATHRILL_JIT_MEMORY_TEST
    ++stats.free_places;
#endif
}

static void remove_free(Block *block)
{
    unsigned index = size_class(block_size(block));
    Block *previous = links(block)->previous;
    Block *next = links(block)->next;
    if (previous) {
        links(previous)->next = next;
    } else {
        free_lists[index] = next;
        if (!next) {
            occupied[index / 64] &= ~(UINT64_C(1) << (index % 64));
        }
    }
    if (next) {
        links(next)->previous = previous;
    }
    block->size = block_size(block);
#ifdef ATHRILL_JIT_MEMORY_TEST
    --stats.free_places;
#endif
}

static Block *find_free(size_t bytes)
{
    unsigned index = size_class(bytes);
    Block *block = free_lists[index];
    for (unsigned i = 0; block && i < OWN_CLASS_LIMIT; ++i) {
        COUNT_STEP();
        if (block_size(block) >= bytes) {
            return block;
        }
        block = links(block)->next;
    }

    /* Every block in a higher class fits. Skip the current class even
     * when its list contains more candidates than we checked. */
    ++index;
    for (unsigned word = index / 64; word < BITMAP_WORDS; ++word) {
        COUNT_STEP();
        uint64_t bits = occupied[word] & (UINT64_MAX << (index % 64));
        if (bits) {
            COUNT_STEP();
            return free_lists[word * 64 + lowest_bit(bits)];
        }
        index = 0;
    }
    return NULL;
}

static Block *new_chunk(size_t bytes)
{
    size_t mapped = (bytes + sizeof(Block) + CHUNK_SIZE - 1) & ~(size_t)(CHUNK_SIZE - 1);
    Block *block = map_chunk(mapped);
    if (!block) {
        return NULL;
    }
    block->previous_size = 0;
    block->size = mapped - sizeof(Block);
    after(block, block->size)->size = 0;
    total_bytes += block->size;
#ifdef ATHRILL_JIT_MEMORY_TEST
    ++stats.chunks;
    stats.mapped_bytes += mapped;
#endif
    return block;
}

void *athrill_jit_memory_alloc(size_t bytes)
{
    /* Leave room for both headers and rounding up to a chunk boundary. */
    if (bytes > SIZE_MAX - 2 * sizeof(Block) - (CHUNK_SIZE - 1)) {
        return NULL;
    }
    bytes = (bytes + sizeof(Block) + 7) & ~(size_t)7;
    if (bytes < MIN_BLOCK) {
        bytes = MIN_BLOCK;
    }

    LOCK_POOL();
#ifdef ATHRILL_JIT_MEMORY_TEST
    stats.last_steps = 0;
#endif
    Block *block = find_free(bytes);
#ifdef ATHRILL_JIT_MEMORY_TEST
    if (stats.last_steps > stats.max_steps) {
        stats.max_steps = stats.last_steps;
    }
#endif
    athrill_jit_memory_protect(0);
    if (block) {
        remove_free(block);
    } else {
        block = new_chunk(bytes);
        if (!block) {
            athrill_jit_memory_protect(1);
            UNLOCK_POOL();
            return NULL;
        }
    }

    /* Take space from the end so the rest can keep its previous size. */
    size_t remaining = block->size - bytes;
    if (remaining >= MIN_BLOCK) {
        block->size = remaining;
        insert_free(block);
        block = after(block, remaining);
        block->previous_size = remaining;
        block->size = bytes;
    }
    after(block, block->size)->previous_size = block->size;
    live_bytes += block->size;
    UNLOCK_POOL();
    return block + 1;
}

static void release_chunk(Block *block)
{
    total_bytes -= block->size;
    size_t mapped = block->size + sizeof(Block);
#ifdef ATHRILL_JIT_MEMORY_TEST
    --stats.chunks;
    stats.mapped_bytes -= mapped;
#endif
    unmap_chunk(block, mapped);
}

/* A large live block can justify keeping several empty chunks. Once the
 * last block goes away, each list entry is a whole chunk. The release
 * rule now permits returning every chunk except the last one. */
static void release_spare_chunks(void)
{
    for (unsigned word = 0; word < BITMAP_WORDS; ++word) {
        while (occupied[word]) {
            Block *block = free_lists[word * 64 + lowest_bit(occupied[word])];
            if (block_size(block) == total_bytes) {
                return;
            }
            remove_free(block);
            release_chunk(block);
        }
    }
}

void athrill_jit_memory_free(void *code)
{
    if (!code) {
        return;
    }
    LOCK_POOL();
    athrill_jit_memory_protect(0);
    Block *block = (Block *)code - 1;
    live_bytes -= block->size;

    if (block->previous_size) {
        Block *previous = (Block *)((unsigned char *)block - block->previous_size);
        if (previous->size & FREE_BIT) {
            remove_free(previous);
            previous->size += block->size;
            block = previous;
        }
    }
    Block *next = after(block, block->size);
    if (next->size & FREE_BIT) {
        remove_free(next);
        block->size += next->size;
        next = after(block, block->size);
    }
    next->previous_size = block->size;

    /* Keep the chunk unless the other chunks alone hold more than
     * one and a half times the live bytes, as in sljit. */
    size_t other_bytes = total_bytes - block->size;
    if (!block->previous_size && !next->size && other_bytes - live_bytes > live_bytes / 2) {
        release_chunk(block);
        if (!live_bytes) {
            release_spare_chunks();
        }
    } else {
        insert_free(block);
    }
    athrill_jit_memory_protect(1);
    UNLOCK_POOL();
}
