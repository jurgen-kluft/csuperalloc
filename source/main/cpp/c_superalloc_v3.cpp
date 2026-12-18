#include "ccore/c_target.h"
#include "ccore/c_bitvec.h"
#include "ccore/c_statevec.h"
#include "ccore/c_debug.h"
#include "ccore/c_limits.h"
#include "ccore/c_memory.h"
#include "ccore/c_math.h"

#include "csuperalloc/c_superalloc_v3.h"

namespace ncore
{
    namespace nsuperallocv3
    {
        enum
        {
            c4KiB   = 12,
            c8KiB   = 13,
            c16KiB  = 14,
            c32KiB  = 15,
            c64KiB  = 16,
            c128KiB = 17,
            c256KiB = 18,
            c512KiB = 19,
            c1MiB   = 20,
            c2MiB   = 21,
            c4MiB   = 22,
            c8MiB   = 23,
            c16MiB  = 24,
            c32MiB  = 25,
            c64MiB  = 26,
            c128MiB = 27,
            c256MiB = 28,
            c512MiB = 29,
            c1GiB   = 30,
            c2GiB   = 31,
            c4GiB   = 32,
        };

        static const u32 cConfigSlots         = 256;
        static const u32 cMaxConfigs          = 255;
        static const u32 cShiftValues         = 32;
        static const u32 cMaxRegionSlotsShift = 11;
        static const u32 cPresenceBytes       = cShiftValues * cShiftValues;
        static const u32 cConfigArraysBytes   = cConfigSlots * (sizeof(chunk_config_t) + sizeof(region_config_t) + sizeof(bin_config_t));
        static const u32 cConfigReserveBytes  = 64 * 1024;
        static const u64 cMaxManagedSize      = (u64)1 << 40;
        CC_STATIC_ASSERT(sizeof(allocator_t) + cConfigArraysBytes + cPresenceBytes + cConfigSlots * (7 * sizeof(u32) + sizeof(bin_stats_t) + 2 * sizeof(cache_class_stats_t) + sizeof(u64)) <= cConfigReserveBytes);
        CC_STATIC_ASSERT(sizeof(allocator_t) % sizeof(u32) == 0);
        CC_STATIC_ASSERT(sizeof(chunk_config_t) == 2);
        CC_STATIC_ASSERT(sizeof(region_config_t) == 2);
        CC_STATIC_ASSERT(sizeof(bin_config_t) == 8);
        CC_STATIC_ASSERT(sizeof(arena_pool_t) == 32);
        CC_STATIC_ASSERT(sizeof(region_t) == 16);
        CC_STATIC_ASSERT(sizeof(chunk_info_t) == 4);
        CC_STATIC_ASSERT(sizeof(block_info_t) == 4);
        CC_STATIC_ASSERT(sizeof(region_info_t) == 4);
        CC_STATIC_ASSERT(sizeof(bin_stats_t) == 32);
        CC_STATIC_ASSERT(sizeof(cache_class_stats_t) == 8);
        CC_STATIC_ASSERT(sizeof(node_t) == 16);
        CC_STATIC_ASSERT(sizeof(chunk_t) == 32);
        CC_STATIC_ASSERT(sizeof(block_t) == 16);
        CC_STATIC_ASSERT(alignof(region_t) <= 4);
        CC_STATIC_ASSERT(alignof(bin_stats_t) <= 4);
        CC_STATIC_ASSERT(alignof(cache_class_stats_t) <= 4);
        CC_STATIC_ASSERT(alignof(node_t) <= 4);
        CC_STATIC_ASSERT(alignof(block_t) <= 4);
        CC_STATIC_ASSERT(alignof(chunk_t) <= 8);

        template <typename T>
        static inline T s_align_up(T value, T alignment)
        { return (value + alignment - 1) & ~(alignment - 1); }

        static bool s_build_chunk_configs(const alloc_config_t* configs, u32 count, chunk_config_t* chunks, u8* presence, u8& chunk_count)
        {
            g_memory_fill(presence, 0xFFFFFFFF, cPresenceBytes);

            chunk_count = 0;
            for (u32 i = 0; i < count; ++i)
            {
                const alloc_config_t& config = configs[i];
                if (config.m_chunk_size_shift >= cShiftValues || config.m_item_cap_shift >= cShiftValues)
                    return false;
                u8& present = presence[config.m_chunk_size_shift * cShiftValues + config.m_item_cap_shift];
                if (present == 0xFF)
                {
                    if (chunk_count == cMaxConfigs)
                        return false;
                    present             = chunk_count;
                    chunks[chunk_count] = {config.m_chunk_size_shift, config.m_item_cap_shift};
                    ++chunk_count;
                }
            }
            return true;
        }

        static void s_build_bin_config_chunks(const alloc_config_t* configs, u32 count, bin_config_t* bins, u8* presence)
        {
            for (u32 i = 0; i < count; ++i)
            {
                // The presence array is used to obtain the index of the chunk configuration corresponding to this bin.
                const alloc_config_t& config          = configs[configs[i].m_alloc_size_index];
                const u8              chunk_cfg_index = presence[config.m_chunk_size_shift * cShiftValues + config.m_item_cap_shift];
                bins[i].m_chunk_cfg_index             = chunk_cfg_index;
            }
        }

        static bool s_build_region_configs(const alloc_config_t* configs, u32 count, region_config_t* regions, u8* presence, u8& region_count)
        {
            for (u32 i = 0; i < cPresenceBytes; ++i)
                presence[i] = 0xFF;

            region_count = 0;
            for (u32 i = 0; i < count; ++i)
            {
                const alloc_config_t& config = configs[i];
                if (config.m_region_size_shift >= cShiftValues || config.m_chunk_size_shift >= cShiftValues)
                    return false;
                u8& present = presence[config.m_region_size_shift * cShiftValues + config.m_chunk_size_shift];
                if (present == 0xFF)
                {
                    if (region_count == cMaxConfigs)
                        return false;
                    present               = region_count;
                    regions[region_count] = {config.m_region_size_shift, config.m_chunk_size_shift};
                    ++region_count;
                }
            }
            return true;
        }

        static void s_build_bin_config_regions(const alloc_config_t* configs, u32 count, bin_config_t* bins, u8* presence)
        {
            for (u32 i = 0; i < count; ++i)
            {
                // The presence array is used to obtain the index of the region configuration corresponding to this bin.
                const alloc_config_t& config           = configs[configs[i].m_alloc_size_index];
                const u8              region_cfg_index = presence[config.m_region_size_shift * cShiftValues + config.m_chunk_size_shift];
                bins[i].m_region_cfg_index             = region_cfg_index;
            }
        }

        static u16 s_arena_pool_allocation_size(u32 type)
        {
            switch (type)
            {
                case cArenaTypeChunk: return (u16)s_align_up<u64>(sizeof(chunk_t), 8);
                case cArenaTypeRegion: return (u16)s_align_up<u64>(sizeof(region_t), 4);
                case cArenaTypeBlock: return (u16)s_align_up<u64>(sizeof(block_t), 4);
                case cArenaTypeNode: return (u16)s_align_up<u64>(sizeof(node_t), 4);
                default: ASSERT(type >= cArenaTypeArray8B && type <= cArenaTypeArray16384B); return (u16)((u32)1 << (type - cArenaTypeArray8B + 3));
            }
        }

        static byte* s_arena_pool_memory_base(allocator_t* a, const arena_pool_t* arena) { return a->m_arena_memory_base + ((u64)arena->m_index << a->m_arena_size_sizeshift); }

        static void s_arena_pool_push_available(allocator_t* a, u16 index)
        {
            arena_pool_t& arena = a->m_arenas[index];
            u16&          head  = a->m_active_arenas[arena.m_type];
            arena.m_prev        = cArenaTypeNone;
            arena.m_next        = head;
            if (head != cArenaTypeNone)
                a->m_arenas[head].m_prev = index;
            head = index;
        }

        static void s_arena_pool_remove_available(allocator_t* a, u16 index)
        {
            arena_pool_t& arena = a->m_arenas[index];
            if (arena.m_prev == cArenaTypeNone)
                a->m_active_arenas[arena.m_type] = arena.m_next;
            else
                a->m_arenas[arena.m_prev].m_next = arena.m_next;
            if (arena.m_next != cArenaTypeNone)
                a->m_arenas[arena.m_next].m_prev = arena.m_prev;
            arena.m_next = arena.m_prev = cArenaTypeNone;
        }

        static void* s_arena_pool_allocate(allocator_t* a, u32 type)
        {
            ASSERT(type < cArenaTypeCount);
            u16        index     = a->m_active_arenas[type];
            const bool activated = index == cArenaTypeNone;
            if (activated)
            {
                index = a->m_free_arena;
                if (index == cArenaTypeNone)
                    return nullptr;
                arena_pool_t& unused     = a->m_arenas[index];
                a->m_free_arena          = unused.m_next;
                unused.m_type            = (u8)type;
                unused.m_allocation_size = s_arena_pool_allocation_size(type);
                unused.m_capacity        = ((u32)1 << a->m_arena_size_sizeshift) / unused.m_allocation_size;
                unused.m_count           = 0;
                unused.m_free_list       = 0xffffffffu;
                unused.m_cursor          = 0;
                unused.m_next = unused.m_prev = cArenaTypeNone;
            }

            arena_pool_t* arena = &a->m_arenas[index];
            byte*         base  = s_arena_pool_memory_base(a, arena);
            void*         ptr;
            if (arena->m_free_list == 0xffffffff)
            {
                const u64 end            = (u64)arena->m_cursor + arena->m_allocation_size;
                const u64 page_size      = (u64)1 << a->m_page_sizeshift;
                const u32 required_pages = (u32)((end + page_size - 1) >> a->m_page_sizeshift);
                if (required_pages > arena->m_committed_pages)
                {
                    byte*     commit_base = base + ((u64)arena->m_committed_pages << a->m_page_sizeshift);
                    const u64 commit_size = (u64)(required_pages - arena->m_committed_pages) << a->m_page_sizeshift;
                    v_alloc_commit(commit_base, (uint_t)commit_size);
                    arena->m_committed_pages = required_pages;
                }

                ptr             = base + arena->m_cursor;
                arena->m_cursor = (u32)end;
            }
            else
            {
                ptr                = base + arena->m_free_list;
                arena->m_free_list = *((u32*)ptr);
            }
            ++arena->m_count;
            if (activated && arena->m_count < arena->m_capacity)
                s_arena_pool_push_available(a, index);
            else if (!activated && arena->m_count == arena->m_capacity)
                s_arena_pool_remove_available(a, index);
            return ptr;
        }

        static void s_arena_pool_free(allocator_t* a, void* ptr)
        {
            ASSERT((uint_t)ptr >= (uint_t)a->m_arena_memory_base && (uint_t)ptr - (uint_t)a->m_arena_memory_base < a->m_arena_memory_size);
            const u16     index = (u16)(((uint_t)ptr - (uint_t)a->m_arena_memory_base) >> a->m_arena_size_sizeshift);
            arena_pool_t* arena = &a->m_arenas[index];
            byte*         base  = s_arena_pool_memory_base(a, arena);
            ASSERT(((uint_t)ptr & 0x3) == 0);
            ASSERT(arena->m_type < cArenaTypeCount && arena->m_count > 0);
            ASSERT(((byte*)ptr - base) % arena->m_allocation_size == 0 && (byte*)ptr < base + arena->m_cursor);
            const bool was_full = arena->m_count == arena->m_capacity;
            --arena->m_count;
            if (arena->m_count == 0)
            {
                if (!was_full)
                    s_arena_pool_remove_available(a, index);
                arena->m_type   = 0xff;
                arena->m_next   = a->m_free_arena;
                arena->m_prev   = cArenaTypeNone;
                a->m_free_arena = index;
                return;
            }
            *((u32*)ptr)       = arena->m_free_list;
            arena->m_free_list = (u32)((byte*)ptr - base);
            if (was_full)
                s_arena_pool_push_available(a, index);
        }

        template <typename T>
        static T* s_cursor_advance(byte*& cursor, u64 count)
        {
            T* result = (T*)cursor;
            cursor += sizeof(T) * count;
            return result;
        }

        static bool s_cursor_commit(byte* base, byte* cursor, u64& committed, u32 page_size)
        {
            const u64 end      = (u64)(cursor - base);
            const u64 required = (end + page_size - 1) & ~((u64)page_size - 1);
            if (required > committed)
            {
                v_alloc_commit(base + committed, (uint_t)(required - committed));
                committed = required;
            }
            return true;
        }

        static inline void s_release_reservation(byte* base, u64 size)
        {
            if (base != nullptr)
                v_alloc_release(base, (uint_t)size);
        }

        static allocator_t* s_release_allocator_reservations(byte* config_base, u64 config_size, byte* arena_base, u64 arena_size, byte* managed_base, u64 managed_size)
        {
            s_release_reservation(config_base, config_size);
            s_release_reservation(arena_base, arena_size);
            s_release_reservation(managed_base, managed_size);
            return nullptr;
        }

        static u64 s_item_size_for_bin(u32 index, u32 divisor)
        {
            const u32 divisor_shift = divisor >> 1;
            const u64 base          = (u64)1 << (3 + (index >> divisor_shift));
            return s_align_up<u64>(base + (base >> divisor_shift) * (index & (divisor - 1)), 8);
        }

        bool validate_alloc_configs(const alloc_config_t* configs, u32 count, u32 D)
        {
            if (configs == nullptr || count == 0 || (D != 2 && D != 4) || count > D * (c2GiB - 3) + 1)
                return false;

            const u32 page_size  = v_alloc_get_page_size();
            const u8  page_shift = v_alloc_get_page_size_shift();
            if (page_size == 0 || (page_size & (page_size - 1)) != 0 || page_size > ((u32)1 << c16KiB) || page_shift >= 32 || ((u32)1 << page_shift) != page_size)
                return false;

            for (u32 i = 0; i < count; ++i)
            {
                const alloc_config_t& config = configs[i];
                if (config.m_alloc_size_index < i || config.m_alloc_size_index >= count || config.m_region_size_shift < c16MiB || config.m_region_size_shift >= cShiftValues || config.m_chunk_size_shift < page_shift ||
                    config.m_chunk_size_shift > config.m_region_size_shift || config.m_region_size_shift - config.m_chunk_size_shift > cMaxRegionSlotsShift || config.m_item_cap_shift > 12)
                    return false;
            }

            for (u32 i = 0; i < count; ++i)
            {
                const alloc_config_t& config = configs[configs[i].m_alloc_size_index];
                if (s_item_size_for_bin(i, D) > ((u64)1 << config.m_chunk_size_shift))
                    return false;
            }
            return true;
        }

        allocator_t* create_allocator(u64 managed_size, u32 arena_size, u32 arena_region_size, const alloc_config_t* configs, u32 count, u32 minimum_size, u32 alignment, u32 D)
        {
            if (minimum_size != 8 || alignment != 8 || !validate_alloc_configs(configs, count, D))
                return nullptr;

            const u32 page_size          = v_alloc_get_page_size();
            const u8  page_shift         = v_alloc_get_page_size_shift();
            const u64 min_region_size    = (u64)1 << c16MiB;
            const u64 pool_total         = arena_size;
            const u64 arena_region_pages = ((u64)arena_region_size + page_size - 1) / page_size;
            if (managed_size < min_region_size || managed_size > cMaxManagedSize || (managed_size & (min_region_size - 1)) != 0 || (u64)(uint_t)managed_size != managed_size || arena_region_size < 65536 || arena_region_size < page_size ||
                arena_region_size > ((u32)1 << c64MiB) || arena_region_pages > 0xffffu || arena_region_size < s_arena_pool_allocation_size(cArenaTypeChunk) || arena_region_size < s_arena_pool_allocation_size(cArenaTypeRegion) ||
                arena_region_size < s_arena_pool_allocation_size(cArenaTypeBlock) || arena_region_size < s_arena_pool_allocation_size(cArenaTypeNode) || (arena_region_size & (arena_region_size - 1)) != 0 || arena_size < arena_region_size ||
                (arena_size & (arena_region_size - 1)) != 0 || (u64)(uint_t)pool_total != pool_total)
                return nullptr;

            const u32 arena_count = arena_size / arena_region_size;
            if (arena_count >= cArenaTypeCountLimit)
                return nullptr;
            const u64 lookup_count = managed_size >> c16MiB;
            if (lookup_count > 0xffffffffu / sizeof(u32))
                return nullptr;

            const u64 config_size = (cConfigReserveBytes + (u64)arena_count * sizeof(arena_pool_t) + lookup_count * sizeof(u32) + page_size - 1) & ~((u64)page_size - 1);
            if (config_size > 0xffffffffu || (u64)(uint_t)config_size != config_size)
                return nullptr;

            byte* managed_memory_base = (byte*)v_alloc_reserve((uint_t)managed_size);
            if (managed_memory_base == nullptr)
                return nullptr;

            byte* arena_memory_base = (byte*)v_alloc_reserve((uint_t)pool_total);
            if (arena_memory_base == nullptr)
            {
                s_release_reservation(managed_memory_base, managed_size);
                return nullptr;
            }

            byte* data_memory_base = (byte*)v_alloc_reserve((uint_t)config_size);
            if (data_memory_base == nullptr)
                return s_release_allocator_reservations(nullptr, config_size, arena_memory_base, pool_total, managed_memory_base, managed_size);

            byte*        cursor    = data_memory_base;
            u64          committed = 0;
            allocator_t* a         = s_cursor_advance<allocator_t>(cursor, 1);
            if (!s_cursor_commit(data_memory_base, cursor, committed, page_size))
                return s_release_allocator_reservations(data_memory_base, config_size, arena_memory_base, pool_total, managed_memory_base, managed_size);

            chunk_config_t*  chunk_config_array  = s_cursor_advance<chunk_config_t>(cursor, cConfigSlots);
            region_config_t* region_config_array = s_cursor_advance<region_config_t>(cursor, cConfigSlots);
            bin_config_t*    bin_config_array    = s_cursor_advance<bin_config_t>(cursor, cConfigSlots);
            arena_pool_t*    arenas              = s_cursor_advance<arena_pool_t>(cursor, arena_count);
            u8*              presence            = s_cursor_advance<u8>(cursor, cPresenceBytes);
            if (!s_cursor_commit(data_memory_base, cursor, committed, page_size))
                return s_release_allocator_reservations(data_memory_base, config_size, arena_memory_base, pool_total, managed_memory_base, managed_size);

            u8 chunk_count = 0;
            if (!s_build_chunk_configs(configs, count, chunk_config_array, presence, chunk_count))
                return s_release_allocator_reservations(data_memory_base, config_size, arena_memory_base, pool_total, managed_memory_base, managed_size);
            s_build_bin_config_chunks(configs, count, bin_config_array, presence);

            u8 region_count = 0;
            if (!s_build_region_configs(configs, count, region_config_array, presence, region_count))
                return s_release_allocator_reservations(data_memory_base, config_size, arena_memory_base, pool_total, managed_memory_base, managed_size);
            s_build_bin_config_regions(configs, count, bin_config_array, presence);

            g_memory_fill(a, 0, sizeof(allocator_t));
            a->m_memory_base          = managed_memory_base;
            a->m_memory_size          = managed_size;
            a->m_arena_memory_base    = arena_memory_base;
            a->m_arena_memory_size    = pool_total;
            a->m_config_memory_base   = data_memory_base;
            a->m_config_memory_size   = config_size;
            a->m_chunk_config_array   = chunk_config_array;
            a->m_region_config_array  = region_config_array;
            a->m_bin_config_array     = bin_config_array;
            a->m_num_bin_configs      = (u16)count;
            a->m_num_chunk_configs    = chunk_count;
            a->m_num_region_configs   = region_count;
            a->m_size_class_divisor   = (u8)D;
            a->m_min_region_sizeshift = c16MiB;
            a->m_arena_size_sizeshift = math::ilog2(arena_region_size);
            a->m_page_sizeshift       = page_shift;
            a->m_arenas               = arenas;
            a->m_num_arenas           = arena_count;
            a->m_free_arena           = 0;

            cursor                                      = presence;
            a->m_active_o_chunks_per_bin_index          = s_cursor_advance<u32>(cursor, count);
            a->m_active_o_region_per_region_index       = s_cursor_advance<u32>(cursor, region_count);
            a->m_unused_o_region_per_region_index       = s_cursor_advance<u32>(cursor, region_count);
            a->m_empty_o_chunks_per_chunk_config_index  = s_cursor_advance<u32>(cursor, chunk_count);
            a->m_cached_o_chunks_per_chunk_config_index = s_cursor_advance<u32>(cursor, chunk_count);
            a->m_cached_o_blocks_per_bin_index          = s_cursor_advance<u32>(cursor, count);
            a->m_bin_stats_array                        = s_cursor_advance<bin_stats_t>(cursor, count);
            a->m_chunk_activity_per_chunk_config        = s_cursor_advance<u64>(cursor, chunk_count);
            a->m_chunk_cache_stat_per_chunk_config      = s_cursor_advance<cache_class_stats_t>(cursor, chunk_count);
            a->m_block_cache_stat_per_bin_index         = s_cursor_advance<cache_class_stats_t>(cursor, count);
            a->m_o_region_lookup_array                  = s_cursor_advance<u32>(cursor, lookup_count);
            if (!s_cursor_commit(data_memory_base, cursor, committed, page_size))
                return s_release_allocator_reservations(data_memory_base, config_size, arena_memory_base, pool_total, managed_memory_base, managed_size);

            g_memory_fill(a->m_bin_stats_array, 0, sizeof(bin_stats_t) * count);
            g_memory_fill(a->m_chunk_activity_per_chunk_config, 0, sizeof(u64) * chunk_count);
            g_memory_fill(a->m_chunk_cache_stat_per_chunk_config, 0, sizeof(cache_class_stats_t) * chunk_count);
            g_memory_fill(a->m_block_cache_stat_per_bin_index, 0, sizeof(cache_class_stats_t) * count);

            g_memory_fill(a->m_active_o_chunks_per_bin_index, 0xffffffffu, sizeof(u32) * count);
            g_memory_fill(a->m_cached_o_blocks_per_bin_index, 0xffffffffu, sizeof(u32) * count);

            for (u32 i = 0; i < count; ++i)
            {
                const u64             size            = s_item_size_for_bin(i, D);
                const alloc_config_t& config          = configs[configs[i].m_alloc_size_index];
                const u64             chunk_size      = (u64)1 << config.m_chunk_size_shift;
                const u32             bitmap_capacity = (u32)1 << config.m_item_cap_shift;
                const u64             fitting_items   = chunk_size / size;
                bin_config_array[i].m_item_size       = (u32)size;
                bin_config_array[i].m_item_capacity   = (u16)(fitting_items < bitmap_capacity ? fitting_items : bitmap_capacity);
            }

            g_memory_fill(a->m_active_o_region_per_region_index, 0xffffffffu, sizeof(u32) * region_count);
            g_memory_fill(a->m_unused_o_region_per_region_index, 0xffffffffu, sizeof(u32) * region_count);

            g_memory_fill(a->m_empty_o_chunks_per_chunk_config_index, 0xffffffffu, sizeof(u32) * chunk_count);
            g_memory_fill(a->m_cached_o_chunks_per_chunk_config_index, 0xffffffffu, sizeof(u32) * chunk_count);

            g_memory_fill(a->m_o_region_lookup_array, 0xffffffffu, sizeof(u32) * lookup_count);

            g_memory_fill(a->m_active_arenas, 0xffffffffu, sizeof(u16) * cArenaTypeCount);

            for (u32 i = 0; i < arena_count; ++i)
            {
                arena_pool_t& pool     = a->m_arenas[i];
                pool.m_type            = 0xff;
                pool.m_allocation_size = 0;
                pool.m_free_list       = 0xffffffffu;
                pool.m_committed_pages = 0;
                pool.m_count           = 0;
                pool.m_capacity        = 0;
                pool.m_index           = (u16)i;
                pool.m_next            = i + 1 < arena_count ? (u16)(i + 1) : cArenaTypeNone;
                pool.m_prev            = cArenaTypeNone;
                pool.m_cursor          = 0;
            }

            return a;
        }

        void shutdown(allocator_t* a)
        {
            if (a == nullptr)
                return;

            if (a->m_memory_base != nullptr)
            {
                v_alloc_release(a->m_memory_base, (uint_t)a->m_memory_size);
                a->m_memory_base = nullptr;
            }
            if (a->m_arena_memory_base != nullptr)
            {
                v_alloc_release(a->m_arena_memory_base, (uint_t)a->m_arena_memory_size);
                a->m_arena_memory_base = nullptr;
            }

            v_alloc_release(a->m_config_memory_base, (uint_t)a->m_config_memory_size);
        }

        static inline u32           s_region_to_offset(allocator_t* a, region_t* region) { return (u32)((byte*)region - a->m_arena_memory_base); }
        static inline region_t*     s_region_from_offset(allocator_t* a, u32 offset) { return (region_t*)(a->m_arena_memory_base + offset); }
        static inline u32           s_chunk_to_offset(allocator_t* a, chunk_t* chunk) { return (u32)((byte*)chunk - a->m_arena_memory_base); }
        static inline chunk_t*      s_chunk_from_offset(allocator_t* a, u32 offset) { return (chunk_t*)(a->m_arena_memory_base + offset); }
        static inline u32           s_block_to_offset(allocator_t* a, block_t* block) { return (u32)((byte*)block - a->m_arena_memory_base); }
        static inline block_t*      s_block_from_offset(allocator_t* a, u32 offset) { return (block_t*)(a->m_arena_memory_base + offset); }
        static inline u32           s_node_to_offset(allocator_t* a, node_t* node) { return (u32)((byte*)node - a->m_arena_memory_base); }
        static inline node_t*       s_node_from_offset(allocator_t* a, u32 offset) { return (node_t*)(a->m_arena_memory_base + offset); }
        static inline const node_t* s_node_from_offset(const allocator_t* a, u32 offset) { return (const node_t*)(a->m_arena_memory_base + offset); }
        static inline u32           s_array_to_offset(allocator_t* a, void* array) { return (u32)((byte*)array - a->m_arena_memory_base); }
        static inline u32*          s_array_from_offset(allocator_t* a, u32 offset) { return (u32*)(a->m_arena_memory_base + offset); }

        static inline chunk_info_t& s_chunk_info(allocator_t* a, chunk_t* chunk)
        {
            node_t* node = s_node_from_offset(a, chunk->m_o_node);
            ASSERT(node->m_chunk.m_object_kind == cNodeObjectChunk);
            return node->m_chunk;
        }

        static inline const chunk_info_t& s_chunk_info(const allocator_t* a, const chunk_t* chunk)
        {
            const node_t* node = s_node_from_offset(a, chunk->m_o_node);
            ASSERT(node->m_chunk.m_object_kind == cNodeObjectChunk);
            return node->m_chunk;
        }

        static inline block_info_t& s_block_info(allocator_t* a, block_t* block)
        {
            node_t* node = s_node_from_offset(a, block->m_o_node);
            ASSERT(node->m_block.m_object_kind == cNodeObjectBlock);
            return node->m_block;
        }

        static inline const block_info_t& s_block_info(const allocator_t* a, const block_t* block)
        {
            const node_t* node = s_node_from_offset(a, block->m_o_node);
            ASSERT(node->m_block.m_object_kind == cNodeObjectBlock);
            return node->m_block;
        }

        static inline region_info_t& s_region_info(allocator_t* a, region_t* region)
        {
            node_t* node = s_node_from_offset(a, region->m_o_node);
            ASSERT(node->m_region.m_object_kind == cNodeObjectRegion);
            return node->m_region;
        }

        static inline const region_info_t& s_region_info(const allocator_t* a, const region_t* region)
        {
            const node_t* node = s_node_from_offset(a, region->m_o_node);
            ASSERT(node->m_region.m_object_kind == cNodeObjectRegion);
            return node->m_region;
        }

        static chunk_t*  s_allocate_chunk_struct(allocator_t* a) { return (chunk_t*)s_arena_pool_allocate(a, cArenaTypeChunk); }
        static block_t*  s_allocate_block_struct(allocator_t* a) { return (block_t*)s_arena_pool_allocate(a, cArenaTypeBlock); }
        static region_t* s_allocate_region_struct(allocator_t* a) { return (region_t*)s_arena_pool_allocate(a, cArenaTypeRegion); }
        static node_t*   s_allocate_node(allocator_t* a) { return (node_t*)s_arena_pool_allocate(a, cArenaTypeNode); }

        static void* s_allocate_array(allocator_t* a, u32 size)
        {
            // 8, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384
            // TODO optimize this using bit manipulation (e.g., find the index using log2(size) - 3)
            void* array = nullptr;
            switch (size)
            {
                case 1:
                case 2:
                case 4:
                case 8: array = s_arena_pool_allocate(a, cArenaTypeArray8B); break;
                case 16: array = s_arena_pool_allocate(a, cArenaTypeArray16B); break;
                case 32: array = s_arena_pool_allocate(a, cArenaTypeArray32B); break;
                case 64: array = s_arena_pool_allocate(a, cArenaTypeArray64B); break;
                case 128: array = s_arena_pool_allocate(a, cArenaTypeArray128B); break;
                case 256: array = s_arena_pool_allocate(a, cArenaTypeArray256B); break;
                case 512: array = s_arena_pool_allocate(a, cArenaTypeArray512B); break;
                case 1024: array = s_arena_pool_allocate(a, cArenaTypeArray1024B); break;
                case 2048: array = s_arena_pool_allocate(a, cArenaTypeArray2048B); break;
                case 4096: array = s_arena_pool_allocate(a, cArenaTypeArray4096B); break;
                case 8192: array = s_arena_pool_allocate(a, cArenaTypeArray8192B); break;
                case 16384: array = s_arena_pool_allocate(a, cArenaTypeArray16384B); break;
                default: ASSERT(size <= 16384); break;
            }

            if (array == nullptr)
            {
                PANICS("Failed to allocate array");
            }

            return array;
        }

        static void s_free_pointer(allocator_t* a, void* ptr) { s_arena_pool_free(a, ptr); }
        static void s_free_chunk_struct(allocator_t* a, chunk_t* chunk) { s_free_pointer(a, (void*)chunk); }
        static void s_free_block_struct(allocator_t* a, block_t* block) { s_free_pointer(a, (void*)block); }
        static void s_free_region_struct(allocator_t* a, region_t* region) { s_free_pointer(a, (void*)region); }
        static void s_free_node(allocator_t* a, node_t* node) { s_free_pointer(a, (void*)node); }
        static void s_free_array(allocator_t* a, void* array) { s_free_pointer(a, array); }

        static void s_list_push_front(allocator_t* a, u32& head, node_t* node)
        {
            const u32 offset = s_node_to_offset(a, node);
            node->m_o_prev   = 0xffffffffu;
            node->m_o_next   = head;
            if (head != 0xffffffffu)
                s_node_from_offset(a, head)->m_o_prev = offset;
            head = offset;
        }

        static node_t* s_list_pop_front(allocator_t* a, u32& head)
        {
            if (head == 0xffffffffu)
                return nullptr;
            node_t* node = s_node_from_offset(a, head);
            head         = node->m_o_next;
            if (head != 0xffffffffu)
                s_node_from_offset(a, head)->m_o_prev = 0xffffffffu;
            node->m_o_next = 0xffffffffu;
            node->m_o_prev = 0xffffffffu;
            return node;
        }

        static void s_list_remove(allocator_t* a, u32& head, node_t* node)
        {
            const u32 offset = s_node_to_offset(a, node);
            if (node->m_o_prev == 0xffffffffu)
            {
                ASSERT(head == offset);
                head = node->m_o_next;
            }
            else
                s_node_from_offset(a, node->m_o_prev)->m_o_next = node->m_o_next;
            if (node->m_o_next != 0xffffffffu)
                s_node_from_offset(a, node->m_o_next)->m_o_prev = node->m_o_prev;
            node->m_o_next = 0xffffffffu;
            node->m_o_prev = 0xffffffffu;
            (void)offset;
        }

        static void s_push_active_region(allocator_t* a, region_t* region)
        {
            node_t* node = s_node_from_offset(a, region->m_o_node);
            ASSERT(node->m_region.m_object_kind == cNodeObjectRegion);
            const u8 region_config_index = node->m_region.m_region_cfg_index;
            s_list_push_front(a, a->m_active_o_region_per_region_index[region_config_index], node);
        }

        static region_t* s_pop_active_region(allocator_t* a, u8 region_config_index)
        {
            u32&    head = a->m_active_o_region_per_region_index[region_config_index];
            node_t* node = s_list_pop_front(a, head);
            if (node == nullptr)
                return nullptr;
            region_t* region = s_region_from_offset(a, node->m_o_object);
            ASSERT(region->m_o_node == s_node_to_offset(a, node));
            ASSERT(node->m_region.m_object_kind == cNodeObjectRegion);
            ASSERT(node->m_region.m_region_cfg_index == region_config_index);
            return region;
        }

        static region_t* s_region_create(allocator_t* a, u8 region_config_index)
        {
            ASSERT(region_config_index < a->m_num_region_configs);
            const region_config_t& config       = a->m_region_config_array[region_config_index];
            const u8               region_shift = config.m_region_size_shift;
            const u8               chunk_shift  = config.m_chunk_size_shift;

            const u32 capacity     = (u32)1 << (region_shift - chunk_shift);
            const u32 lookup_span  = (u32)1 << (region_shift - a->m_min_region_sizeshift);
            const u64 lookup_count = a->m_memory_size >> a->m_min_region_sizeshift;
            if ((u64)a->m_next_region_index + lookup_span > lookup_count)
                return nullptr;
            ASSERT(a->m_next_region_index <= 0xffffu);

            region_t* region = s_allocate_region_struct(a);
            if (region == nullptr)
            {
                PANICS("Failed to allocate v3 region metadata");
                return nullptr;
            }
            node_t* node = s_allocate_node(a);
            if (node == nullptr)
            {
                s_free_region_struct(a, region);
                PANICS("Failed to allocate v3 region list node");
                return nullptr;
            }
            const u32 array_size = capacity * sizeof(u32);
            u32*      slots      = (u32*)s_allocate_array(a, array_size);
            if (slots == nullptr)
            {
                s_free_node(a, node);
                s_free_region_struct(a, region);
                return nullptr;
            }

            region->m_count           = 0;
            region->m_capacity        = (u16)capacity;
            region->m_free_slot_index = 0;
            region->m_free_list       = 0xffffu;
            region->m_o_array         = s_array_to_offset(a, slots);
            region->m_o_node          = s_node_to_offset(a, node);
            node->m_region            = {region_config_index, (u8)cNodeObjectRegion, (u16)a->m_next_region_index};
            node->m_o_next            = 0xffffffffu;
            node->m_o_prev            = 0xffffffffu;
            node->m_o_object          = s_region_to_offset(a, region);

            const u32 region_offset = s_region_to_offset(a, region);
            for (u32 i = 0; i < lookup_span; ++i)
                a->m_o_region_lookup_array[a->m_next_region_index + i] = region_offset;
            a->m_next_region_index += lookup_span;
            s_push_active_region(a, region);
            return region;
        }

        static void s_push_active_chunk(allocator_t* a, chunk_t* chunk)
        {
            ASSERT(chunk->m_item_count > 0 && chunk->m_item_count < chunk->m_item_capacity);
            node_t* node = s_node_from_offset(a, chunk->m_o_node);
            ASSERT(node->m_chunk.m_object_kind == cNodeObjectChunk);
            const u8 bin_index = node->m_chunk.m_bin_index;
            s_list_push_front(a, a->m_active_o_chunks_per_bin_index[bin_index], node);
        }

        static void s_push_empty_chunk(allocator_t* a, chunk_t* chunk)
        {
            ASSERT(chunk->m_item_count == 0);
            node_t* node = s_node_from_offset(a, chunk->m_o_node);
            ASSERT(node->m_chunk.m_object_kind == cNodeObjectChunk);
            const u8 chunk_config_index = a->m_bin_config_array[node->m_chunk.m_bin_index].m_chunk_cfg_index;
            s_list_push_front(a, a->m_empty_o_chunks_per_chunk_config_index[chunk_config_index], node);
        }

        static void s_remove_empty_chunk(allocator_t* a, chunk_t* chunk)
        {
            ASSERT(chunk->m_item_count == 0);
            node_t* node = s_node_from_offset(a, chunk->m_o_node);
            ASSERT(node->m_chunk.m_object_kind == cNodeObjectChunk);
            const u8 chunk_config_index = a->m_bin_config_array[node->m_chunk.m_bin_index].m_chunk_cfg_index;
            s_list_remove(a, a->m_empty_o_chunks_per_chunk_config_index[chunk_config_index], node);
        }

        static chunk_t* s_pop_active_chunk(allocator_t* a, u8 bin_index)
        {
            u32&    head = a->m_active_o_chunks_per_bin_index[bin_index];
            node_t* node = s_list_pop_front(a, head);
            if (node == nullptr)
                return nullptr;
            chunk_t* chunk = s_chunk_from_offset(a, node->m_o_object);
            ASSERT(chunk->m_o_node == s_node_to_offset(a, node));
            ASSERT(node->m_chunk.m_object_kind == cNodeObjectChunk);
            ASSERT(node->m_chunk.m_bin_index == bin_index);
            return chunk;
        }

        static void s_region_push_slot(allocator_t* a, region_t* region, u16 index)
        {
            u32* slot_array     = s_array_from_offset(a, region->m_o_array);
            slot_array[index]   = region->m_free_list;
            region->m_free_list = index;
        }

        static s32 s_region_pop_slot(allocator_t* a, region_t* region)
        {
            if (region->m_free_list != 0xffffu)
            {
                const u16  index      = region->m_free_list;
                const u32* slot_array = s_array_from_offset(a, region->m_o_array);
                region->m_free_list   = (u16)slot_array[index];
                return index;
            }
            if (region->m_free_slot_index == region->m_capacity)
                return -1;
            return region->m_free_slot_index++;
        }

        static void s_region_assign_slot(allocator_t* a, region_t* region, u16 index, u32 offset)
        {
            u32* slots   = s_array_from_offset(a, region->m_o_array);
            slots[index] = offset;
            if (++region->m_count == region->m_capacity)
                s_pop_active_region(a, s_region_info(a, region).m_region_cfg_index);
        }

        static void s_region_release_slot(allocator_t* a, region_t* region, u16 index)
        {
            s_region_push_slot(a, region, index);
            const bool was_full = region->m_count == region->m_capacity;
            ASSERT(region->m_count > 0);
            --region->m_count;
            if (was_full)
                s_push_active_region(a, region);
        }

        static byte* s_region_slot_address(allocator_t const* a, region_t const* region, u16 index)
        {
            const region_info_t& info       = s_region_info(a, region);
            const u8             slot_shift = a->m_region_config_array[info.m_region_cfg_index].m_chunk_size_shift;
            return a->m_memory_base + ((u64)info.m_lookup_index << a->m_min_region_sizeshift) + ((u64)index << slot_shift);
        }

        static void s_increment_counter(u32& counter)
        {
            if (counter < 0xffffffffu)
                ++counter;
        }

        static void s_record_chunk_allocation(allocator_t* a, u8 bin_index) { s_increment_counter(a->m_bin_stats_array[bin_index].m_chunk_allocations_since_maintenance); }
        static void s_record_block_allocation(allocator_t* a, u8 bin_index) { s_increment_counter(a->m_bin_stats_array[bin_index].m_block_allocations_since_maintenance); }
        static void s_record_chunk_cache_reuse(allocator_t* a, u8 bin_index) { s_increment_counter(a->m_bin_stats_array[bin_index].m_chunk_cache_reuse_hits_since_maintenance); }
        static void s_record_block_cache_reuse(allocator_t* a, u8 bin_index) { s_increment_counter(a->m_bin_stats_array[bin_index].m_block_cache_reuse_hits_since_maintenance); }

        static u32 s_chunk_cache_size(const allocator_t* a, u8 chunk_config_index) { return (u32)1 << a->m_chunk_config_array[chunk_config_index].m_chunk_size_shift; }

        static bool s_can_cache(const allocator_t* a, const cache_class_stats_t& stats, u32 bytes)
        { return stats.m_cached_bytes <= stats.m_cache_budget_bytes && a->m_cached_bytes <= a->m_cache_budget_bytes && bytes <= stats.m_cache_budget_bytes - stats.m_cached_bytes && bytes <= a->m_cache_budget_bytes - a->m_cached_bytes; }

        static void s_cache_chunk(allocator_t* a, chunk_t* chunk)
        {
            const u8             bin_index          = s_chunk_info(a, chunk).m_bin_index;
            const u8             chunk_config_index = a->m_bin_config_array[bin_index].m_chunk_cfg_index;
            cache_class_stats_t& stats              = a->m_chunk_cache_stat_per_chunk_config[chunk_config_index];
            const u32            bytes              = s_chunk_cache_size(a, chunk_config_index);
            node_t*              node               = s_node_from_offset(a, chunk->m_o_node);
            ASSERT(node->m_o_object == s_chunk_to_offset(a, chunk));
            ASSERT(node->m_chunk.m_object_kind == cNodeObjectChunk);
            s_list_push_front(a, a->m_cached_o_chunks_per_chunk_config_index[chunk_config_index], node);
            stats.m_cached_bytes += bytes;
            a->m_cached_bytes += bytes;
        }

        static void s_cache_block(allocator_t* a, block_t* block)
        {
            const u32 bytes = block->m_pages << a->m_page_sizeshift;
            node_t*   node  = s_node_from_offset(a, block->m_o_node);
            ASSERT(node->m_o_object == s_block_to_offset(a, block));
            ASSERT(node->m_block.m_object_kind == cNodeObjectBlock);
            const u8             bin_index = node->m_block.m_bin_index;
            cache_class_stats_t& stats     = a->m_block_cache_stat_per_bin_index[bin_index];
            s_list_push_front(a, a->m_cached_o_blocks_per_bin_index[bin_index], node);
            stats.m_cached_bytes += bytes;
            a->m_cached_bytes += bytes;
        }

        static chunk_t* s_pop_cached_chunk(allocator_t* a, u8 bin_index)
        {
            const u8 chunk_config_index = a->m_bin_config_array[bin_index].m_chunk_cfg_index;
            node_t*  node               = s_list_pop_front(a, a->m_cached_o_chunks_per_chunk_config_index[chunk_config_index]);
            if (node == nullptr)
                return nullptr;
            chunk_t* chunk = s_chunk_from_offset(a, node->m_o_object);
            ASSERT(node->m_chunk.m_object_kind == cNodeObjectChunk);
            ASSERT(a->m_bin_config_array[node->m_chunk.m_bin_index].m_chunk_cfg_index == chunk_config_index);
            cache_class_stats_t& stats = a->m_chunk_cache_stat_per_chunk_config[chunk_config_index];
            const u32            bytes = s_chunk_cache_size(a, chunk_config_index);
            stats.m_cached_bytes -= bytes;
            a->m_cached_bytes -= bytes;
            s_record_chunk_cache_reuse(a, bin_index);
            return chunk;
        }

        static chunk_t* s_pop_empty_chunk(allocator_t* a, u8 bin_index)
        {
            const u8 chunk_config_index = a->m_bin_config_array[bin_index].m_chunk_cfg_index;
            node_t*  node               = s_list_pop_front(a, a->m_empty_o_chunks_per_chunk_config_index[chunk_config_index]);
            if (node == nullptr)
                return nullptr;
            chunk_t* chunk = s_chunk_from_offset(a, node->m_o_object);
            ASSERT(node->m_chunk.m_object_kind == cNodeObjectChunk);
            ASSERT(chunk->m_item_count == 0);
            ASSERT(a->m_bin_config_array[node->m_chunk.m_bin_index].m_chunk_cfg_index == chunk_config_index);
            return chunk;
        }

        static block_t* s_pop_cached_block(allocator_t* a, u8 bin_index)
        {
            node_t* node = s_list_pop_front(a, a->m_cached_o_blocks_per_bin_index[bin_index]);
            if (node == nullptr)
                return nullptr;
            block_t* block = s_block_from_offset(a, node->m_o_object);
            ASSERT(node->m_block.m_object_kind == cNodeObjectBlock);
            ASSERT(node->m_block.m_bin_index == bin_index);
            cache_class_stats_t& stats = a->m_block_cache_stat_per_bin_index[bin_index];
            const u32            bytes = block->m_pages << a->m_page_sizeshift;
            stats.m_cached_bytes -= bytes;
            a->m_cached_bytes -= bytes;
            s_record_block_cache_reuse(a, bin_index);
            return block;
        }

        static void s_block_decommit(allocator_t* a, block_t* block)
        {
            if (block->m_pages > 0)
            {
                region_t*    region  = s_region_from_offset(a, block->m_o_region);
                byte*        address = s_region_slot_address(a, region, s_block_info(a, block).m_slot_index);
                const uint_t size    = (uint_t)block->m_pages << a->m_page_sizeshift;
                v_alloc_decommit(address, size);
            }
        }

        static void s_block_release(allocator_t* a, region_t* region, block_t* block)
        {
            s_region_release_slot(a, region, s_block_info(a, block).m_slot_index);
            s_free_node(a, s_node_from_offset(a, block->m_o_node));
            s_free_block_struct(a, block);
        }

        static chunk_t* s_chunk_create(allocator_t* a, region_t* region, u8 bin_index)
        {
            chunk_t* chunk = s_pop_empty_chunk(a, bin_index);
            if (chunk == nullptr)
                chunk = s_pop_cached_chunk(a, bin_index);
            if (chunk != nullptr)
            {
                const bin_config_t& bin            = a->m_bin_config_array[bin_index];
                s_chunk_info(a, chunk).m_bin_index = bin_index;
                chunk->m_bin0                      = 0;
                if (chunk->m_o_bin1 != 0xffffffffu)
                {
                    u32*      array = s_array_from_offset(a, chunk->m_o_bin1);
                    const u32 size  = (u32)1 << (a->m_chunk_config_array[bin.m_chunk_cfg_index].m_item_cap_shift - 3);
                    // TODO: this is not necessary since we are lazily initializing the bin1 array
                    g_memory_fill(array, 0, size);
                }
                chunk->m_item_capacity   = bin.m_item_capacity;
                chunk->m_item_count      = 0;
                chunk->m_item_size       = (u16)bin.m_item_size;
                chunk->m_item_free_index = 0;
                s_push_empty_chunk(a, chunk);
                return chunk;
            }

            ASSERT(region->m_count < region->m_capacity);
            ASSERT(region->m_free_list != 0xffffu || region->m_free_slot_index < region->m_capacity);
            chunk = s_allocate_chunk_struct(a);
            if (chunk == nullptr)
            {
                PANICS("Failed to allocate v3 chunk metadata");
                return nullptr;
            }
            node_t* node = s_allocate_node(a);
            if (node == nullptr)
            {
                s_free_chunk_struct(a, chunk);
                PANICS("Failed to allocate v3 chunk list node");
                return nullptr;
            }

            const bin_config_t& bin   = a->m_bin_config_array[bin_index];
            const u8            shift = a->m_chunk_config_array[bin.m_chunk_cfg_index].m_item_cap_shift;
            void*               bin1  = nullptr;
            if (shift > 6)
            {
                bin1 = s_allocate_array(a, (u32)1 << (shift - 3));
                if (bin1 == nullptr)
                {
                    s_free_node(a, node);
                    s_free_chunk_struct(a, chunk);
                    return nullptr;
                }
            }

            const u32 tag_bytes = ((u32)1 << shift) * sizeof(u32);
            void*     tags      = s_allocate_array(a, tag_bytes);
            if (tags == nullptr)
            {
                if (bin1 != nullptr)
                    s_free_array(a, bin1);
                s_free_node(a, node);
                s_free_chunk_struct(a, chunk);
                return nullptr;
            }
            g_memory_fill(tags, 0, tag_bytes);

            const s32 slot_index = s_region_pop_slot(a, region);
            ASSERT(slot_index >= 0);
            const u8 slot_shift = a->m_region_config_array[s_region_info(a, region).m_region_cfg_index].m_chunk_size_shift;
            v_alloc_commit(s_region_slot_address(a, region, (u16)slot_index), (uint_t)1 << slot_shift);

            chunk->m_o_tags          = s_array_to_offset(a, tags);
            chunk->m_o_region        = s_region_to_offset(a, region);
            chunk->m_bin0            = 0;
            chunk->m_o_bin1          = bin1 == nullptr ? 0xffffffffu : s_array_to_offset(a, bin1);
            chunk->m_item_capacity   = bin.m_item_capacity;
            chunk->m_item_count      = 0;
            chunk->m_item_size       = (u16)bin.m_item_size;
            chunk->m_item_free_index = 0;
            chunk->m_o_node          = s_node_to_offset(a, node);
            const u32 offset         = s_chunk_to_offset(a, chunk);
            node->m_chunk            = {bin_index, (u8)cNodeObjectChunk, (u16)slot_index};
            node->m_o_next           = 0xffffffffu;
            node->m_o_prev           = 0xffffffffu;
            node->m_o_object         = offset;
            s_region_assign_slot(a, region, node->m_chunk.m_slot_index, offset);
            s_push_empty_chunk(a, chunk);
            return chunk;
        }

        static block_t* s_block_create(allocator_t* a, region_t* region, u8 bin_index)
        {
            block_t* block = s_pop_cached_block(a, bin_index);
            if (block != nullptr)
            {
                block->m_tag = 0;
                s_record_block_allocation(a, bin_index);
                return block;
            }

            ASSERT(region->m_count < region->m_capacity);
            ASSERT(region->m_free_list != 0xffffu || region->m_free_slot_index < region->m_capacity);

            const bin_config_t& bin         = a->m_bin_config_array[bin_index];
            const u64           page_size   = (u64)1 << a->m_page_sizeshift;
            const u32           pages       = (u32)(((u64)bin.m_item_size + page_size - 1) >> a->m_page_sizeshift);
            const u64           commit_size = (u64)pages << a->m_page_sizeshift;
            ASSERT(pages > 0);
            ASSERT(commit_size <= ((u64)1 << a->m_region_config_array[s_region_info(a, region).m_region_cfg_index].m_chunk_size_shift));

            block = s_allocate_block_struct(a);
            if (block == nullptr)
            {
                PANICS("Failed to allocate v3 block metadata");
                return nullptr;
            }
            node_t* node = s_allocate_node(a);
            if (node == nullptr)
            {
                s_free_block_struct(a, block);
                PANICS("Failed to allocate v3 block list node");
                return nullptr;
            }

            const s32 slot_index = s_region_pop_slot(a, region);
            ASSERT(slot_index >= 0);

            byte* address = s_region_slot_address(a, region, (u16)slot_index);
            v_alloc_commit(address, (uint_t)commit_size);

            block->m_pages    = pages;
            block->m_o_region = s_region_to_offset(a, region);
            block->m_tag      = 0;
            block->m_o_node   = s_node_to_offset(a, node);
            node->m_block     = {bin_index, (u8)cNodeObjectBlock, (u16)slot_index};
            node->m_o_next    = 0xffffffffu;
            node->m_o_prev    = 0xffffffffu;
            node->m_o_object  = s_block_to_offset(a, block);
            s_region_assign_slot(a, region, node->m_block.m_slot_index, s_block_to_offset(a, block));
            s_record_block_allocation(a, bin_index);
            return block;
        }

        static bool s_block_free(allocator_t* a, block_t* block)
        {
            region_t*            region       = s_region_from_offset(a, block->m_o_region);
            const u8             bin_index    = s_block_info(a, block).m_bin_index;
            cache_class_stats_t& stats        = a->m_block_cache_stat_per_bin_index[bin_index];
            const u32            cached_bytes = block->m_pages << a->m_page_sizeshift;
            if (s_can_cache(a, stats, cached_bytes))
            {
                s_cache_block(a, block);
                return true;
            }

            s_block_decommit(a, block);
            s_block_release(a, region, block);
            return true;
        }

        static void s_remove_active_chunk(allocator_t* a, chunk_t* chunk)
        {
            const u8 bin_index = s_chunk_info(a, chunk).m_bin_index;
            node_t*  node      = s_node_from_offset(a, chunk->m_o_node);
            ASSERT(node->m_chunk.m_object_kind == cNodeObjectChunk);
            s_list_remove(a, a->m_active_o_chunks_per_bin_index[bin_index], node);
        }

        static void s_chunk_decommit(allocator_t* a, chunk_t* chunk)
        {
            region_t*    region  = s_region_from_offset(a, chunk->m_o_region);
            byte*        address = s_region_slot_address(a, region, s_chunk_info(a, chunk).m_slot_index);
            const uint_t size    = (uint_t)1 << a->m_region_config_array[s_region_info(a, region).m_region_cfg_index].m_chunk_size_shift;
            v_alloc_decommit(address, size);
        }

        static void s_chunk_release(allocator_t* a, region_t* region, chunk_t* chunk)
        {
            if (chunk->m_o_bin1 != 0xffffffffu)
                s_free_array(a, s_array_from_offset(a, chunk->m_o_bin1));
            if (chunk->m_o_tags != 0xffffffffu)
                s_free_array(a, s_array_from_offset(a, chunk->m_o_tags));
            s_region_release_slot(a, region, s_chunk_info(a, chunk).m_slot_index);
            s_free_node(a, s_node_from_offset(a, chunk->m_o_node));
            s_free_chunk_struct(a, chunk);
        }

        static void* s_chunk_allocate_item(allocator_t* a, chunk_t* chunk)
        {
            const u32 capacity = chunk->m_item_capacity;
            ASSERT(chunk->m_item_count < capacity);
            const bool was_empty = chunk->m_item_count == 0;
            if (was_empty)
                s_remove_empty_chunk(a, chunk);

            region_t* region        = s_region_from_offset(a, chunk->m_o_region);
            byte*     chunk_address = s_region_slot_address(a, region, s_chunk_info(a, chunk).m_slot_index);
            const u32 item_size     = chunk->m_item_size;

            u32 index;
            if (chunk->m_o_bin1 == 0xffffffffu)
            {
                const s32 free_item = nbitvec6::find_free_and_remove(&chunk->m_bin0, capacity);
                index               = (free_item >= 0) ? (u32)free_item : chunk->m_item_free_index++;
            }
            else
            {
                u64*      bin1      = (u64*)s_array_from_offset(a, chunk->m_o_bin1);
                const s32 free_item = nbitvec12::find_free_and_remove(&chunk->m_bin0, bin1, chunk->m_item_free_index);
                if (free_item < 0)
                {
                    index = chunk->m_item_free_index++;
                    nbitvec12::tick_used_lazy(&chunk->m_bin0, bin1, capacity, index);
                }
                else
                {
                    index = (u32)free_item;
                }
            }

            u32* tags   = s_array_from_offset(a, chunk->m_o_tags);
            tags[index] = 0;

            chunk->m_item_count += 1;
            if (chunk->m_item_count == capacity)
            {
                if (!was_empty)
                    s_remove_active_chunk(a, chunk);
            }
            else if (was_empty)
                s_push_active_chunk(a, chunk);
            s_record_chunk_allocation(a, s_chunk_info(a, chunk).m_bin_index);
            return chunk_address + (u64)index * item_size;
        }

        static void s_chunk_free_item(allocator_t* a, chunk_t* chunk, void* item)
        {
            ASSERT(chunk->m_item_count > 0);
            const u32 capacity      = chunk->m_item_capacity;
            const u32 item_size     = chunk->m_item_size;
            region_t* region        = s_region_from_offset(a, chunk->m_o_region);
            byte*     chunk_address = s_region_slot_address(a, region, s_chunk_info(a, chunk).m_slot_index);
            ASSERT((uint_t)item >= (uint_t)chunk_address);
            const u32 offset = (u32)((uint_t)item - (uint_t)chunk_address);
            const u32 index  = (u32)(offset / item_size);
            ASSERT(index < chunk->m_item_free_index);
            ASSERT((index * item_size) == offset);

            if (chunk->m_o_bin1 == 0xffffffffu)
            {
                ASSERT(!nbitvec6::get(&chunk->m_bin0, capacity, index));
                nbitvec6::set_free(&chunk->m_bin0, capacity, index);
            }
            else
            {
                u64* bin1 = (u64*)s_array_from_offset(a, chunk->m_o_bin1);
                ASSERT(!nbitvec12::get(&chunk->m_bin0, bin1, capacity, index));
                nbitvec12::set_free(&chunk->m_bin0, bin1, capacity, index);
            }

            const bool was_full = chunk->m_item_count == capacity;
            chunk->m_item_count -= 1;

            if (chunk->m_item_count == 0)
            {
                if (!was_full)
                    s_remove_active_chunk(a, chunk);
                s_push_empty_chunk(a, chunk);
            }
            else
            {
                if (was_full)
                    s_push_active_chunk(a, chunk);
            }
        }

        // Maintain allocator statistics and update cache budget based on recent activity.
        static void s_allocator_maintain(allocator_t* a, u32 cached_byte_budget)
        {
            u64 total_activity = 0;
            for (u32 chunk_config_index = 0; chunk_config_index < a->m_num_chunk_configs; ++chunk_config_index)
                a->m_chunk_activity_per_chunk_config[chunk_config_index] = 0;

            for (u32 bin_index = 0; bin_index < a->m_num_bin_configs; ++bin_index)
            {
                bin_stats_t& stats                               = a->m_bin_stats_array[bin_index];
                stats.m_chunk_allocations_last_maintenance       = stats.m_chunk_allocations_since_maintenance;
                stats.m_chunk_cache_reuse_hits_last_maintenance  = stats.m_chunk_cache_reuse_hits_since_maintenance;
                stats.m_block_allocations_last_maintenance       = stats.m_block_allocations_since_maintenance;
                stats.m_block_cache_reuse_hits_last_maintenance  = stats.m_block_cache_reuse_hits_since_maintenance;
                stats.m_chunk_allocations_since_maintenance      = 0;
                stats.m_chunk_cache_reuse_hits_since_maintenance = 0;
                stats.m_block_allocations_since_maintenance      = 0;
                stats.m_block_cache_reuse_hits_since_maintenance = 0;
                const u8 chunk_config_index                      = a->m_bin_config_array[bin_index].m_chunk_cfg_index;
                a->m_chunk_activity_per_chunk_config[chunk_config_index] += stats.m_chunk_allocations_last_maintenance;
                total_activity += (u64)stats.m_chunk_allocations_last_maintenance + stats.m_block_allocations_last_maintenance;
            }

            u32 activity_shift = 0;
            for (u64 scaled_activity = total_activity; scaled_activity > 0xffffffffu; scaled_activity >>= 1)
                ++activity_shift;

            const u64 scaled_total_activity = total_activity >> activity_shift;
            if (scaled_total_activity > 0)
            {
                a->m_cache_budget_bytes = cached_byte_budget;
                for (u32 chunk_config_index = 0; chunk_config_index < a->m_num_chunk_configs; ++chunk_config_index)
                {
                    const u64            activity = a->m_chunk_activity_per_chunk_config[chunk_config_index];
                    cache_class_stats_t& stats    = a->m_chunk_cache_stat_per_chunk_config[chunk_config_index];
                    stats.m_cache_budget_bytes    = (u32)(((u64)cached_byte_budget * (activity >> activity_shift)) / scaled_total_activity);
                }
                for (u32 bin_index = 0; bin_index < a->m_num_bin_configs; ++bin_index)
                {
                    const u64            activity = a->m_bin_stats_array[bin_index].m_block_allocations_last_maintenance;
                    cache_class_stats_t& stats    = a->m_block_cache_stat_per_bin_index[bin_index];
                    stats.m_cache_budget_bytes    = (u32)(((u64)cached_byte_budget * activity) / scaled_total_activity);
                }
            }
            else
            {
                for (u32 chunk_config_index = 0; chunk_config_index < a->m_num_chunk_configs; ++chunk_config_index)
                {
                    cache_class_stats_t& stats = a->m_chunk_cache_stat_per_chunk_config[chunk_config_index];
                    stats.m_cache_budget_bytes = 0;
                }
                for (u32 bin_index = 0; bin_index < a->m_num_bin_configs; ++bin_index)
                {
                    cache_class_stats_t& stats = a->m_block_cache_stat_per_bin_index[bin_index];
                    stats.m_cache_budget_bytes = 0;
                }
            }
            for (u32 chunk_config_index = 0; chunk_config_index < a->m_num_chunk_configs; ++chunk_config_index)
            {
                const u32            chunk_size  = s_chunk_cache_size(a, chunk_config_index);
                u32                  offset      = a->m_empty_o_chunks_per_chunk_config_index[chunk_config_index];
                cache_class_stats_t& chunk_stats = a->m_chunk_cache_stat_per_chunk_config[chunk_config_index];
                while (offset != 0xffffffffu)
                {
                    node_t* node = s_node_from_offset(a, offset);
                    ASSERT(node->m_chunk.m_object_kind == cNodeObjectChunk);
                    ASSERT(a->m_bin_config_array[node->m_chunk.m_bin_index].m_chunk_cfg_index == chunk_config_index);
                    const u32 next  = node->m_o_next;
                    chunk_t*  chunk = s_chunk_from_offset(a, node->m_o_object);
                    if (s_can_cache(a, chunk_stats, chunk_size))
                    {
                        s_remove_empty_chunk(a, chunk);
                        s_cache_chunk(a, chunk);
                    }
                    else
                    {
                        region_t* region = s_region_from_offset(a, chunk->m_o_region);
                        s_chunk_decommit(a, chunk);
                        s_remove_empty_chunk(a, chunk);
                        s_chunk_release(a, region, chunk);
                    }
                    offset = next;
                }
            }

            for (u32 chunk_config_index = 0; chunk_config_index < a->m_num_chunk_configs; ++chunk_config_index)
            {
                cache_class_stats_t& stats = a->m_chunk_cache_stat_per_chunk_config[chunk_config_index];
                if (stats.m_cached_bytes <= stats.m_cache_budget_bytes)
                    continue;

                const u32 chunk_bytes = s_chunk_cache_size(a, chunk_config_index);

                u32 offset = a->m_cached_o_chunks_per_chunk_config_index[chunk_config_index];
                while (offset != 0xffffffffu && stats.m_cached_bytes > stats.m_cache_budget_bytes)
                {
                    node_t* node = s_node_from_offset(a, offset);
                    ASSERT(node->m_chunk.m_object_kind == cNodeObjectChunk);
                    ASSERT(a->m_bin_config_array[node->m_chunk.m_bin_index].m_chunk_cfg_index == chunk_config_index);
                    const u32 next   = node->m_o_next;
                    chunk_t*  chunk  = s_chunk_from_offset(a, node->m_o_object);
                    region_t* region = s_region_from_offset(a, chunk->m_o_region);
                    s_chunk_decommit(a, chunk);
                    s_list_remove(a, a->m_cached_o_chunks_per_chunk_config_index[chunk_config_index], node);
                    stats.m_cached_bytes -= chunk_bytes;
                    a->m_cached_bytes -= chunk_bytes;
                    s_chunk_release(a, region, chunk);
                    offset = next;
                }
            }

            for (u32 bin_index = 0; bin_index < a->m_num_bin_configs; ++bin_index)
            {
                cache_class_stats_t& stats = a->m_block_cache_stat_per_bin_index[bin_index];
                if (stats.m_cached_bytes <= stats.m_cache_budget_bytes)
                    continue;

                u32 offset = a->m_cached_o_blocks_per_bin_index[bin_index];
                while (offset != 0xffffffffu && stats.m_cached_bytes > stats.m_cache_budget_bytes)
                {
                    node_t* node = s_node_from_offset(a, offset);
                    ASSERT(node->m_block.m_object_kind == cNodeObjectBlock);
                    ASSERT(node->m_block.m_bin_index == bin_index);
                    const u32 next   = node->m_o_next;
                    block_t*  block  = s_block_from_offset(a, node->m_o_object);
                    region_t* region = s_region_from_offset(a, block->m_o_region);
                    s_block_decommit(a, block);
                    s_list_remove(a, a->m_cached_o_blocks_per_bin_index[bin_index], node);
                    const u32 block_bytes = block->m_pages << a->m_page_sizeshift;
                    stats.m_cached_bytes -= block_bytes;
                    a->m_cached_bytes -= block_bytes;
                    s_block_release(a, region, block);
                    offset = next;
                }
            }
        }

        static bool s_get_chunk_or_block_from_pointer(allocator_t* a, const void* ptr, chunk_t*& chunk, block_t*& block)
        {
            chunk = nullptr;
            block = nullptr;

            const uint_t address    = (uint_t)ptr;
            const uint_t memorybase = (uint_t)a->m_memory_base;
            if (address < memorybase)
                return false;
            const u64 memory_offset = (u64)(address - memorybase);
            if (memory_offset >= a->m_memory_size)
                return false;

            const u32 lookup_index  = (u32)(memory_offset >> a->m_min_region_sizeshift);
            const u32 region_offset = a->m_o_region_lookup_array[lookup_index];
            if (region_offset == 0xffffffffu)
                return false;
            ASSERT(region_offset < a->m_arena_memory_size);

            region_t*            region      = s_region_from_offset(a, region_offset);
            const region_info_t& region_info = s_region_info(a, region);
            ASSERT(region_info.m_region_cfg_index < a->m_num_region_configs);
            ASSERT(region_info.m_lookup_index <= lookup_index);
            const region_config_t& region_config      = a->m_region_config_array[region_info.m_region_cfg_index];
            const u64              region_base_offset = (u64)region_info.m_lookup_index << a->m_min_region_sizeshift;
            const u64              region_size        = (u64)1 << region_config.m_region_size_shift;
            ASSERT(memory_offset >= region_base_offset && memory_offset - region_base_offset < region_size);
            CC_UNUSED(region_size);

            const u32 slot_index = (u32)((memory_offset - region_base_offset) >> region_config.m_chunk_size_shift);
            ASSERT(slot_index < region->m_capacity);
            if (slot_index >= region->m_free_slot_index)
                return false;

            const u32* offset_array  = s_array_from_offset(a, region->m_o_array);
            const u32  object_offset = offset_array[slot_index];
            ASSERT(object_offset < a->m_arena_memory_size);
            const u32 pool_index = object_offset >> a->m_arena_size_sizeshift;
            ASSERT(pool_index < a->m_num_arenas);
            const arena_pool_t& pool           = a->m_arenas[pool_index];
            const u32           pool_offset    = pool_index << a->m_arena_size_sizeshift;
            const u32           object_in_pool = object_offset - pool_offset;
            ASSERT(pool.m_count > 0);
            ASSERT(pool.m_allocation_size > 0);
            ASSERT(object_in_pool < pool.m_cursor);
            ASSERT(object_in_pool % pool.m_allocation_size == 0);
            CC_UNUSED(object_in_pool);

            ASSERT(pool.m_type == cArenaTypeChunk || pool.m_type == cArenaTypeBlock);
            if (pool.m_type == cArenaTypeBlock)
            {
                block_t*            candidate = s_block_from_offset(a, object_offset);
                const block_info_t& info      = s_block_info(a, candidate);
                ASSERT(info.m_slot_index == slot_index);
                ASSERT(candidate->m_o_region == region_offset);
                ASSERT(info.m_bin_index < a->m_num_bin_configs);
                (void)info;
                ASSERT(candidate->m_pages > 0);

                const u64 slot_offset = region_base_offset + ((u64)slot_index << region_config.m_chunk_size_shift);
                const u64 block_size  = (u64)candidate->m_pages << a->m_page_sizeshift;
                if (memory_offset < slot_offset || memory_offset - slot_offset >= block_size)
                    return false;
                block = candidate;
                return true;
            }

            chunk_t*            candidate = s_chunk_from_offset(a, object_offset);
            const chunk_info_t& info      = s_chunk_info(a, candidate);
            ASSERT(info.m_slot_index == slot_index);
            ASSERT(candidate->m_o_region == region_offset);
            ASSERT(info.m_bin_index < a->m_num_bin_configs);
            (void)info;

            const u64 slot_offset = region_base_offset + ((u64)slot_index << region_config.m_chunk_size_shift);
            const u64 slot_size   = (u64)1 << region_config.m_chunk_size_shift;
            ASSERT(memory_offset >= slot_offset && memory_offset - slot_offset < slot_size);
            CC_UNUSED(slot_offset);
            CC_UNUSED(slot_size);
            chunk = candidate;
            return true;
        }

        static const bin_config_t* s_get_bin_config_for_size(const allocator_t* a, u32 alloc_size)
        {
            if (alloc_size == 0 || alloc_size > ((u32)1 << c2GiB))
                return nullptr;

            const u32 size = (alloc_size + 7) & ~(u32)7;

            const u32 value         = size - 1;
            const u32 exponent      = (u32)math::ilog2(value);
            const u32 divisor_shift = a->m_size_class_divisor == 2 ? 1 : 2;
            const u32 offset        = ((value - ((u32)1 << exponent)) >> (exponent - divisor_shift)) + 1;
            const u32 bin           = ((exponent - 3) << divisor_shift) + offset;
            return bin < a->m_num_bin_configs ? &a->m_bin_config_array[bin] : nullptr;
        }

        void* allocate(allocator_t* a, u32 size)
        {
            if (a == nullptr)
                return nullptr;

            const bin_config_t* bin = s_get_bin_config_for_size(a, size);
            if (bin == nullptr)
                return nullptr;
            const u32 bin_index = (u32)(bin - a->m_bin_config_array);

            if (bin->m_item_capacity == 1)
            {
                region_t* region             = nullptr;
                const u32 region_node_offset = a->m_active_o_region_per_region_index[bin->m_region_cfg_index];
                if (region_node_offset != 0xffffffffu)
                    region = s_region_from_offset(a, s_node_from_offset(a, region_node_offset)->m_o_object);
                else if (a->m_cached_o_blocks_per_bin_index[bin_index] == 0xffffffffu)
                    region = s_region_create(a, bin->m_region_cfg_index);

                if (region == nullptr && a->m_cached_o_blocks_per_bin_index[bin_index] == 0xffffffffu)
                    return nullptr;

                block_t* block = s_block_create(a, region, (u8)bin_index);
                if (block == nullptr)
                    return nullptr;

                const block_info_t& info = s_block_info(a, block);
                region                   = s_region_from_offset(a, block->m_o_region);
                return s_region_slot_address(a, region, info.m_slot_index);
            }

            const u32 active_chunk_node = a->m_active_o_chunks_per_bin_index[bin_index];
            if (active_chunk_node != 0xffffffffu)
            {
                chunk_t* chunk = s_chunk_from_offset(a, s_node_from_offset(a, active_chunk_node)->m_o_object);
                return s_chunk_allocate_item(a, chunk);
            }

            const u8   chunk_config_index = bin->m_chunk_cfg_index;
            const bool has_reusable_chunk = a->m_empty_o_chunks_per_chunk_config_index[chunk_config_index] != 0xffffffffu || a->m_cached_o_chunks_per_chunk_config_index[chunk_config_index] != 0xffffffffu;
            region_t*  region             = nullptr;
            const u32  region_node_offset = a->m_active_o_region_per_region_index[bin->m_region_cfg_index];
            if (region_node_offset != 0xffffffffu)
                region = s_region_from_offset(a, s_node_from_offset(a, region_node_offset)->m_o_object);
            else if (!has_reusable_chunk)
                region = s_region_create(a, bin->m_region_cfg_index);

            if (region == nullptr && !has_reusable_chunk)
                return nullptr;

            chunk_t* chunk = s_chunk_create(a, region, (u8)bin_index);
            if (chunk == nullptr)
                return nullptr;
            return s_chunk_allocate_item(a, chunk);
        }

        void maintain(allocator_t* a, u32 cached_byte_budget)
        {
            // Perform cache maintenance and prune cached objects according to the budget.
            s_allocator_maintain(a, cached_byte_budget);
        }

        void deallocate(allocator_t* a, void* item)
        {
            if (a == nullptr || item == nullptr)
                return;

            chunk_t* chunk = nullptr;
            block_t* block = nullptr;
            if (!s_get_chunk_or_block_from_pointer(a, item, chunk, block))
                return;

            if (chunk != nullptr)
                s_chunk_free_item(a, chunk, item);
            else if (block != nullptr)
                s_block_free(a, block);
        }

        namespace ntest
        {
            bool                build_chunk_configs(const alloc_config_t* configs, u32 count, chunk_config_t* chunks, u8* presence, u8& chunk_count) { return s_build_chunk_configs(configs, count, chunks, presence, chunk_count); }
            bool                build_region_configs(const alloc_config_t* configs, u32 count, region_config_t* regions, u8* presence, u8& region_count) { return s_build_region_configs(configs, count, regions, presence, region_count); }
            const bin_config_t* get_bin_config_for_size(const allocator_t* a, u32 alloc_size) { return s_get_bin_config_for_size(a, alloc_size); }
            region_t*           create_region(allocator_t* a, u8 region_config_index) { return s_region_create(a, region_config_index); }
            void                push_active_region(allocator_t* a, region_t* region) { s_push_active_region(a, region); }
            region_t*           pop_active_region(allocator_t* a, u8 region_config_index) { return s_pop_active_region(a, region_config_index); }
            s32                 pop_region_slot(allocator_t* a, region_t* region) { return s_region_pop_slot(a, region); }
            void                push_region_slot(allocator_t* a, region_t* region, u16 index) { s_region_push_slot(a, region, index); }
            void                push_active_chunk(allocator_t* a, chunk_t* chunk) { s_push_active_chunk(a, chunk); }
            chunk_t*            pop_active_chunk(allocator_t* a, u8 bin_index) { return s_pop_active_chunk(a, bin_index); }
            chunk_t*            create_chunk(allocator_t* a, region_t* region, u8 bin_index) { return s_chunk_create(a, region, bin_index); }
            block_t*            create_block(allocator_t* a, region_t* region, u8 bin_index) { return s_block_create(a, region, bin_index); }
            bool                free_block(allocator_t* a, block_t* block) { return s_block_free(a, block); }
            void*               allocate_chunk_item(allocator_t* a, chunk_t* chunk) { return s_chunk_allocate_item(a, chunk); }
            void                free_chunk_item(allocator_t* a, chunk_t* chunk, void* item) { s_chunk_free_item(a, chunk, item); }
            void*               arena_pool_allocate(allocator_t* a, u32 type) { return s_arena_pool_allocate(a, type); }
            void                arena_pool_free(allocator_t* a, void* ptr) { s_arena_pool_free(a, ptr); }
            bool                get_chunk_or_block_from_pointer(allocator_t* a, const void* ptr, chunk_t*& chunk, block_t*& block) { return s_get_chunk_or_block_from_pointer(a, ptr, chunk, block); }
            void                maintain(allocator_t* a, u32 cached_byte_budget) { s_allocator_maintain(a, cached_byte_budget); }
        }  // namespace ntest

        bool get_size(allocator_t* a, void* ptr, u32& size)
        {
            if (a == nullptr || ptr == nullptr)
                return false;

            chunk_t* chunk = nullptr;
            block_t* block = nullptr;
            if (!s_get_chunk_or_block_from_pointer(a, ptr, chunk, block))
                return false;

            size = 0;
            if (chunk != nullptr)
            {
                size = chunk->m_item_size;
                return true;
            }
            if (block != nullptr)
            {
                size = block->m_pages << a->m_page_sizeshift;
                return true;
            }
            return false;
        }

        static u32* s_chunk_tag_from_pointer(allocator_t* a, chunk_t* chunk, const void* ptr)
        {
            const region_t*     region        = s_region_from_offset(a, chunk->m_o_region);
            const chunk_info_t& chunk_info    = s_chunk_info(a, chunk);
            byte*               chunk_address = s_region_slot_address(a, region, chunk_info.m_slot_index);
            ASSERT((uint_t)ptr >= (uint_t)chunk_address);
            const u32 offset = (u32)((uint_t)ptr - (uint_t)chunk_address);
            const u32 index  = offset / chunk->m_item_size;
            ASSERT(index < chunk->m_item_free_index);
            u32* tags = s_array_from_offset(a, chunk->m_o_tags);
            return &tags[index];
        }

        bool set_tag(allocator_t* a, void* ptr, u32 assoc)
        {
            if (a == nullptr || ptr == nullptr)
                return false;

            chunk_t* chunk = nullptr;
            block_t* block = nullptr;
            if (!s_get_chunk_or_block_from_pointer(a, ptr, chunk, block))
                return false;

            if (chunk != nullptr)
            {
                u32* tag = s_chunk_tag_from_pointer(a, chunk, ptr);
                if (tag == nullptr)
                    return false;
                *tag = assoc;
                return true;
            }
            else if (block != nullptr)
            {
                block->m_tag = assoc;
                return true;
            }
            return false;
        }

        bool get_tag(allocator_t* a, void* ptr, u32& tag)
        {
            if (a == nullptr || ptr == nullptr)
                return false;

            chunk_t* chunk = nullptr;
            block_t* block = nullptr;
            if (!s_get_chunk_or_block_from_pointer(a, ptr, chunk, block))
                return false;

            if (chunk != nullptr)
            {
                const u32* item_tag = s_chunk_tag_from_pointer(a, chunk, ptr);
                if (item_tag == nullptr)
                    return false;
                tag = *item_tag;
                return true;
            }
            if (block != nullptr)
            {
                tag = block->m_tag;
                return true;
            }
            return false;
        }

    }  // namespace nsuperallocv3

}  // namespace ncore
