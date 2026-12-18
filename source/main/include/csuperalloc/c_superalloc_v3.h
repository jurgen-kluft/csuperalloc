#ifndef __C_SUPERALLOC_V3_PRIVATE_H__
#define __C_SUPERALLOC_V3_PRIVATE_H__

#include "ccore/c_target.h"

namespace ncore
{
    namespace nsuperallocv3
    {
        struct region_config_t
        {
            u8 m_region_size_shift;
            u8 m_chunk_size_shift;
        };

        struct chunk_config_t
        {
            u8 m_chunk_size_shift;
            u8 m_item_cap_shift;
        };

        struct alloc_config_t
        {
            u8 m_alloc_size_index;   // Same-or-larger class supplying chunk/region settings
            u8 m_region_size_shift;  // Shift for the region size
            u8 m_chunk_size_shift;   // Shift for the chunk size
            u8 m_item_cap_shift;     // Shift for the item capacity
        };

        struct bin_config_t
        {
            u8  m_chunk_cfg_index;   // Index into the chunk configuration array
            u8  m_region_cfg_index;  // Index into the region configuration array
            u16 m_item_capacity;     // Maximum number of items in the region -> chunk(>1) or block(1)
            u32 m_item_size;         // Size of each item
        };

        struct region_t
        {
            u16 m_count;            // Occupied chunk/block slots, including cached objects.
            u16 m_capacity;         // Number of chunk/block slots in the region.
            u16 m_free_slot_index;  // index of the first never-used slot
            u16 m_free_list;        // 0xffff when empty
            u32 m_o_array;          // arena offset of the slot array
            u32 m_o_node;           // Arena offset of the region's list node.
        };

        struct chunk_t  // 32 bytes
        {
            u64 m_bin0;
            u32 m_o_bin1;
            u32 m_o_tags;
            u32 m_o_region;
            u32 m_o_node;
            u16 m_item_free_index;
            u16 m_item_capacity;
            u16 m_item_count;
            u16 m_item_size;
        };

        struct block_t  // 16 bytes
        {
            u32 m_pages;
            u32 m_o_region;
            u32 m_tag;
            u32 m_o_node;
        };

        struct bin_stats_t
        {
            u32 m_chunk_allocations_since_maintenance;
            u32 m_chunk_allocations_last_maintenance;
            u32 m_chunk_cache_reuse_hits_since_maintenance;
            u32 m_chunk_cache_reuse_hits_last_maintenance;
            u32 m_block_allocations_since_maintenance;
            u32 m_block_allocations_last_maintenance;
            u32 m_block_cache_reuse_hits_since_maintenance;
            u32 m_block_cache_reuse_hits_last_maintenance;
        };

        struct cache_class_stats_t
        {
            u32 m_cached_bytes;
            u32 m_cache_budget_bytes;
        };

        enum node_object_kind_t
        {
            cNodeObjectChunk  = 0,
            cNodeObjectBlock  = 1,
            cNodeObjectRegion = 2,
        };

        struct chunk_info_t
        {
            u8  m_bin_index;
            u8  m_object_kind;
            u16 m_slot_index;
        };

        struct block_info_t
        {
            u8  m_bin_index;
            u8  m_object_kind;
            u16 m_slot_index;
        };

        struct region_info_t
        {
            u8  m_region_cfg_index;
            u8  m_object_kind;
            u16 m_lookup_index;
        };

        struct node_t
        {
            u32 m_o_next;
            u32 m_o_prev;
            u32 m_o_object;
            union
            {
                chunk_info_t  m_chunk;
                block_info_t  m_block;
                region_info_t m_region;
            };
        };

        enum arena_pool_type_t
        {
            cArenaTypeChunk       = 0,
            cArenaTypeRegion      = 1,
            cArenaTypeBlock       = 2,
            cArenaTypeNode        = 3,
            cArenaTypeArray8B     = 4,
            cArenaTypeArray16B    = 5,
            cArenaTypeArray32B    = 6,
            cArenaTypeArray64B    = 7,
            cArenaTypeArray128B   = 8,
            cArenaTypeArray256B   = 9,
            cArenaTypeArray512B   = 10,
            cArenaTypeArray1024B  = 11,
            cArenaTypeArray2048B  = 12,
            cArenaTypeArray4096B  = 13,
            cArenaTypeArray8192B  = 14,
            cArenaTypeArray16384B = 15,
            cArenaTypeCount       = cArenaTypeArray16384B + 1
        };

        enum
        {
            cArenaTypeNone       = 0xffff,
            cArenaTypeCountLimit = 16384
        };

        struct arena_pool_t
        {
            u32 m_free_list;
            u32 m_count;
            u32 m_capacity;
            u32 m_cursor;
            u32 m_reserved0;
            u16 m_committed_pages;
            u16 m_allocation_size;
            u16 m_index;
            u16 m_next;
            u16 m_prev;
            u8  m_type;
            u8  m_reserved1;
        };

        struct allocator_t
        {
            u32*                 m_active_o_chunks_per_bin_index;           // Active chunks, indexed by zero-based allocation size class.
            u32*                 m_active_o_region_per_region_index;        // Active regions, indexed by zero-based region configuration index.
            u32*                 m_unused_o_region_per_region_index;        // Unused regions, indexed by zero-based region configuration index.
            u32*                 m_empty_o_chunks_per_chunk_config_index;   // Pending empty chunks, indexed by chunk configuration.
            u32*                 m_cached_o_chunks_per_chunk_config_index;  // Budgeted empty chunks, indexed by chunk configuration.
            u32*                 m_cached_o_blocks_per_bin_index;           // Empty blocks, indexed by allocation size class.
            cache_class_stats_t* m_chunk_cache_stat_per_chunk_config;       // Cache usage and allowance, indexed by chunk configuration.
            cache_class_stats_t* m_block_cache_stat_per_bin_index;          // Cache usage and allowance, indexed by allocation size class.

            u16              m_num_bin_configs;
            u16              m_num_chunk_configs;
            u16              m_num_region_configs;
            bin_config_t*    m_bin_config_array;                 // Ordered by zero-based allocation size class.
            bin_stats_t*     m_bin_stats_array;                  // Allocation and reuse activity, indexed by allocation size class.
            u64*             m_chunk_activity_per_chunk_config;  // Aggregated chunk allocation activity for maintenance.
            chunk_config_t*  m_chunk_config_array;
            region_config_t* m_region_config_array;

            u8   m_size_class_divisor;  // D, either 2, 4 or 8
            u8   m_page_sizeshift;
            s8   m_min_region_sizeshift;
            s8   m_arena_size_sizeshift;
            u32* m_o_region_lookup_array;

            byte* m_memory_base;
            u64   m_memory_size;
            u32   m_next_region_index;

            byte*         m_arena_memory_base;
            u64           m_arena_memory_size;
            arena_pool_t* m_arenas;
            u32           m_num_arenas;
            u32           m_cached_bytes;        // Total committed managed-memory bytes retained by global caches.
            u32           m_cache_budget_bytes;  // Global cache ceiling set by maintain.
            u16           m_free_arena;
            u16           m_active_arenas[cArenaTypeCount];

            byte* m_config_memory_base;
            u64   m_config_memory_size;
        };

        // Validates configs against D and the current system page size. Configs must
        // contain consecutive indices starting at zero. Each m_alloc_size_index must
        // select the same or a larger class; its chunk and region settings are used
        // for that bin. The largest configured class must not exceed 2 GiB.
        // Each region must be at least 16 MiB, with page-sized or larger slots and
        // at most 2048 slots. Its size and slot shifts must be below 32; chunk item
        // capacity shifts must be at most 12, and each aligned item size must fit in
        // its selected chunk.
        bool validate_alloc_configs(const alloc_config_t* configs, u32 count, u32 D);

        // managed_size must be a nonzero multiple of 16 MiB, no greater than 1 TiB.
        // arena_region_size must be a power of two, between 64 KiB and 64 MiB, at
        // least one system page, and its system page count must fit in u16.
        // arena_size must be a nonzero multiple of it, fit in 32-bit offsets, and
        // contain fewer than 16384 arena regions. D must be 2, 4 or 8;
        // minimum_size and alignment must both be 8.
        // Configs can be checked separately with validate_alloc_configs.
        // Creation can still fail for invalid size/pool arguments or memory
        // reservation/commit failures.
        allocator_t* create_allocator(u64 managed_size, u32 arena_size, u32 arena_region_size, const alloc_config_t* configs, u32 count, u32 minimum_size, u32 alignment, u32 D);

        // A successful shutdown invalidates the allocator pointer. If shutdown fails,
        // the allocator remains valid only for retrying shutdown.
        void shutdown(allocator_t* allocator);

        // Runs cache maintenance, distributes the global cache-byte budget by
        // bin activity (aggregated by chunk configuration for chunks), and prunes
        // cached objects. Returns false if virtual memory decommit fails.
        void maintain(allocator_t* allocator, u32 cached_byte_budget);

        // Allocator API
        void* allocate(allocator_t* a, u32 size);
        void  deallocate(allocator_t* a, void* item);
        bool  get_size(allocator_t* a, void* ptr, u32& size);
        // Tags start at zero on allocation, including reused allocations.
        // Interior pointers refer to their containing item. Invalid lookups return
        // false; get_tag leaves its output unchanged on failure.
        bool set_tag(allocator_t* a, void* ptr, u32 assoc);
        bool get_tag(allocator_t* a, void* ptr, u32& tag);

        namespace ntest
        {
            bool                build_chunk_configs(const alloc_config_t* configs, u32 count, chunk_config_t* chunks, u8* presence, u8& chunk_count);
            bool                build_region_configs(const alloc_config_t* configs, u32 count, region_config_t* regions, u8* presence, u8& region_count);
            const bin_config_t* get_bin_config_for_size(const allocator_t* allocator, u32 alloc_size);
            // allocator and region_config_index must identify a valid configuration.
            region_t* create_region(allocator_t* allocator, u8 region_config_index);
            // Push requires a region with capacity not already on a list; pop returns nullptr if empty.
            void      push_active_region(allocator_t* allocator, region_t* region);
            region_t* pop_active_region(allocator_t* allocator, u8 region_config_index);
            // Slot helpers do not change the region's count or active-list membership.
            // Pop returns -1 when no virgin or recycled slot remains.
            s32  pop_region_slot(allocator_t* allocator, region_t* region);
            void push_region_slot(allocator_t* allocator, region_t* region, u16 index);
            // Push requires an active chunk not already on a list; pop returns nullptr if empty.
            void     push_active_chunk(allocator_t* allocator, chunk_t* chunk);
            chunk_t* pop_active_chunk(allocator_t* allocator, u8 bin_index);
            // If no compatible cached chunk exists, region must be the active-list
            // head for the bin's region configuration and have an available slot.
            // Chunk item size must not exceed 65535; larger items must use blocks.
            // Chunk creation commits the whole chunk before publishing it.
            chunk_t* create_chunk(allocator_t* allocator, region_t* region, u8 bin_index);
            // A compatible cached block may be returned from a different region.
            block_t* create_block(allocator_t* allocator, region_t* region, u8 bin_index);
            // block must be live. On decommit failure, its metadata remains allocated.
            bool free_block(allocator_t* allocator, block_t* block);
            // chunk must be the active-list head for its allocation bin.
            void* allocate_chunk_item(allocator_t* allocator, chunk_t* chunk);
            // item must be a live allocation belonging to chunk.
            void free_chunk_item(allocator_t* allocator, chunk_t* chunk, void* item);
            void maintain(allocator_t* allocator, u32 cached_byte_budget);

            // Resolve a pointer within a mapped chunk or committed block; only one output is set.
            bool get_chunk_or_block_from_pointer(allocator_t* allocator, const void* ptr, chunk_t*& chunk, block_t*& block);

            void* arena_pool_allocate(allocator_t* allocator, u32 type);
            void  arena_pool_free(allocator_t* allocator, void* ptr);
        }  // namespace ntest
    }  // namespace nsuperallocv3
}  // namespace ncore

#endif
