#include "ccore/c_memory.h"
#include "ccore/c_debug.h"
#include "cunittest/cunittest.h"

#include "csuperalloc/c_superalloc_v3.h"

using namespace ncore;
using namespace ncore::nsuperallocv3;

struct test_panic_exception_t
{
};

class test_panic_handler_t : public panichandler_t
{
public:
    u32 m_calls = 0;

    bool handle_panic(const char*, s32, const char*)
    {
        ++m_calls;
#ifndef _NO_EXCEPTIONS
        throw test_panic_exception_t();
#else
        return false;
#endif
    }
};

class test_panic_scope_t
{
public:
    test_panic_scope_t() { gSetPanicHandler(&m_handler); }
    ~test_panic_scope_t() { gSetPanicHandler(nullptr); }

    test_panic_handler_t m_handler;
};

static const alloc_config_t s_test_configs[] = {
    {0, 24, 14, 11}, {1, 24, 14, 10}, {2, 24, 14, 10}, {3, 24, 14, 10},
    {4, 24, 15, 10}, {5, 24, 15, 10}, {6, 24, 16, 10}, {7, 25, 20, 0},
};

static const u32 s_test_capacities[cArenaTypeCount] = {
    8192, 8192, 8192, 8192, 8192, 8192, 8192, 8192,
    8192, 8192, 8192, 8192, 8192, 8192, 8192, 8192,
};

static allocator_t* initialize_test(u64 managed_size, u32 slot_capacity)
{
    u32 capacities[cArenaTypeCount];
    for (u32 i = 0; i < cArenaTypeCount; ++i)
        capacities[i] = slot_capacity;
    return create_allocator(managed_size, capacities, s_test_configs, DARRAYSIZE(s_test_configs), 8, 8, 2);
}

static u32 pool_type(allocator_t* a, const void* ptr)
{
    const uint_t address = (uint_t)ptr;
    for (u32 i = 0; i < cArenaTypeCount; ++i)
    {
        const arena_pool_t& pool = a->m_arenas[i];
        if (address >= (uint_t)pool.m_base && address - (uint_t)pool.m_base < pool.m_reserved_size)
            return i;
    }
    return cArenaTypeCount;
}

static arena_pool_t& pool_for(allocator_t* a, const void* ptr)
{
    const u32 type = pool_type(a, ptr);
    ASSERT(type < cArenaTypeCount);
    return a->m_arenas[type];
}

static byte* pool_base(allocator_t* a, const arena_pool_t& pool)
{
    CC_UNUSED(a);
    return pool.m_base;
}

static byte* ref_at(allocator_t* a, u32 ref)
{
    const u32 type = ref >> 24;
    ASSERT(type < cArenaTypeCount);
    const arena_pool_t& pool = a->m_arenas[type];
    return pool.m_base + (u64)(ref & 0x00ffffffu) * pool.m_allocation_size;
}

static u32 ref_for(allocator_t* a, const void* ptr)
{
    const u32 type = pool_type(a, ptr);
    ASSERT(type < cArenaTypeCount);
    const arena_pool_t& pool = a->m_arenas[type];
    return (type << 24) | (u32)(((uint_t)ptr - (uint_t)pool.m_base) / pool.m_allocation_size);
}

static void free_test_item(allocator_t* a, void* ptr)
{
    if (ptr != nullptr)
        ntest::arena_pool_free(a, pool_type(a, ptr), ptr);
}

static node_t* node_at(allocator_t* a, u32 offset)
{
    return (node_t*)ref_at(a, offset);
}

static chunk_info_t& chunk_info_for(allocator_t* a, chunk_t* chunk)
{
    return node_at(a, chunk->m_o_node)->m_chunk;
}

static block_info_t& block_info_for(allocator_t* a, block_t* block)
{
    return node_at(a, block->m_o_node)->m_block;
}

static region_info_t& region_info_for(allocator_t* a, region_t* region)
{
    return node_at(a, region->m_o_node)->m_region;
}

static bin_stats_t* bin_stats_for(allocator_t* a, u32 bin_index)
{
    return &a->m_bin_stats_array[bin_index];
}

static cache_class_stats_t* chunk_cache_stats_for(allocator_t* a, u32 chunk_config_index)
{
    return &a->m_chunk_cache_stat_per_chunk_config[chunk_config_index];
}

static cache_class_stats_t* block_cache_stats_for(allocator_t* a, u32 bin_index)
{
    return &a->m_block_cache_stat_per_bin_index[bin_index];
}

static const bin_config_t* reference_bin(const allocator_t* a, u32 request)
{
    if (request == 0)
        return nullptr;
    const u64 size = ((u64)request + 7) & ~(u64)7;
    for (u32 i = 0; i < a->m_num_bin_configs; ++i)
    {
        const u32 exponent = 3 + i / a->m_size_class_divisor;
        const u64 base = (u64)1 << exponent;
        const u64 class_size = base + (base / a->m_size_class_divisor) * (i % a->m_size_class_divisor);
        if (size <= class_size)
            return &a->m_bin_config_array[i];
    }
    return nullptr;
}

UNITTEST_SUITE_BEGIN(superalloc_v3)
{
    UNITTEST_FIXTURE(initialization)
    {
        UNITTEST_FIXTURE_SETUP() {}
        UNITTEST_FIXTURE_TEARDOWN() {}

        UNITTEST_TEST(rejects_invalid_sizes)
        {
            const u64 region_size = (u64)1 << 24;
            const u32 slot_capacity = 8192;
            CHECK_TRUE(initialize_test(0, slot_capacity) == nullptr);
            CHECK_TRUE(initialize_test(region_size + 1, slot_capacity) == nullptr);
            CHECK_TRUE(create_allocator(((u64)1 << 40) + region_size, s_test_capacities, s_test_configs, DARRAYSIZE(s_test_configs), 8, 8, 2) == nullptr);
            CHECK_TRUE(initialize_test(region_size, 0) == nullptr);
            CHECK_TRUE(create_allocator(region_size, nullptr, s_test_configs, DARRAYSIZE(s_test_configs), 8, 8, 2) == nullptr);
            u32 capacities[cArenaTypeCount];
            for (u32 i = 0; i < cArenaTypeCount; ++i)
                capacities[i] = 1;
            for (u32 i = 0; i < cArenaTypeCount; ++i)
            {
                capacities[i] = 0;
                CHECK_TRUE(create_allocator(region_size, capacities, s_test_configs, DARRAYSIZE(s_test_configs), 8, 8, 2) == nullptr);
                capacities[i] = cArenaSlotCountLimit + 1;
                CHECK_TRUE(create_allocator(region_size, capacities, s_test_configs, DARRAYSIZE(s_test_configs), 8, 8, 2) == nullptr);
                capacities[i] = 1;
            }
            capacities[cArenaTypeArray8B] = cArenaSlotCountLimit;
            allocator_t* max_capacity = create_allocator(region_size, capacities, s_test_configs, DARRAYSIZE(s_test_configs), 8, 8, 2);
            CHECK_TRUE(max_capacity != nullptr);
            if (max_capacity != nullptr)
            {
                CHECK_EQUAL((u32)cArenaSlotCountLimit, max_capacity->m_arenas[cArenaTypeArray8B].m_capacity);
                CHECK_EQUAL((u32)0, max_capacity->m_arenas[cArenaTypeArray8B].m_committed_pages);
                shutdown(max_capacity);
            }
            shutdown(nullptr);
        }

        UNITTEST_TEST(initializes_configurations_and_pools)
        {
            const u32 slot_capacity = 8192;
            allocator_t* a = initialize_test((u64)2 << 24, slot_capacity);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            CHECK_EQUAL((u16)DARRAYSIZE(s_test_configs), a->m_num_bin_configs);
            CHECK_TRUE(a->m_num_chunk_configs > 0);
            CHECK_TRUE(a->m_num_region_configs > 0);
            CHECK_EQUAL((s8)24, a->m_min_region_sizeshift);
            CHECK_TRUE((byte*)a == a->m_config_memory_base);
            CHECK_TRUE((byte*)a->m_chunk_config_array == (byte*)(a + 1));
            CHECK_TRUE((byte*)a->m_region_config_array == (byte*)(a + 1) + 256 * sizeof(chunk_config_t));
            CHECK_TRUE((byte*)a->m_bin_config_array == (byte*)(a + 1) + 256 * (sizeof(chunk_config_t) + sizeof(region_config_t)));
            CHECK_TRUE(a->m_empty_o_chunks_per_chunk_config_index == a->m_unused_o_region_per_region_index + a->m_num_region_configs);
            CHECK_TRUE(a->m_cached_o_chunks_per_chunk_config_index == a->m_empty_o_chunks_per_chunk_config_index + a->m_num_chunk_configs);
            CHECK_TRUE(a->m_cached_o_blocks_per_bin_index == a->m_cached_o_chunks_per_chunk_config_index + a->m_num_chunk_configs);
            CHECK_TRUE((byte*)a->m_bin_stats_array == (byte*)(a->m_cached_o_blocks_per_bin_index + a->m_num_bin_configs));
            CHECK_TRUE((uint_t)a->m_chunk_activity_per_chunk_config % alignof(u64) == 0);
            CHECK_TRUE((byte*)a->m_chunk_activity_per_chunk_config >= (byte*)(a->m_bin_stats_array + a->m_num_bin_configs));
            CHECK_TRUE(a->m_chunk_cache_stat_per_chunk_config == (cache_class_stats_t*)(a->m_chunk_activity_per_chunk_config + a->m_num_chunk_configs));
            CHECK_TRUE(a->m_block_cache_stat_per_bin_index == a->m_chunk_cache_stat_per_chunk_config + a->m_num_chunk_configs);
            CHECK_TRUE(a->m_o_region_lookup_array == (u32*)(a->m_block_cache_stat_per_bin_index + a->m_num_bin_configs));
            CHECK_EQUAL((u32)0xffffffff, a->m_o_region_lookup_array[0]);
            CHECK_EQUAL((u32)0xffffffff, a->m_o_region_lookup_array[1]);

            u32 next_chunk = 0;
            u32 next_region = 0;
            for (u32 i = 0; i < a->m_num_bin_configs; ++i)
            {
                const alloc_config_t& config = s_test_configs[i];
                const bin_config_t& bin = a->m_bin_config_array[i];
                CHECK_EQUAL((u32)0xffffffff, a->m_active_o_chunks_per_bin_index[config.m_alloc_size_index]);
                CHECK_TRUE(bin.m_chunk_cfg_index < a->m_num_chunk_configs);
                CHECK_TRUE(bin.m_region_cfg_index < a->m_num_region_configs);
                if (bin.m_chunk_cfg_index < a->m_num_chunk_configs && bin.m_region_cfg_index < a->m_num_region_configs)
                {
                    const chunk_config_t& chunk = a->m_chunk_config_array[bin.m_chunk_cfg_index];
                    const region_config_t& region = a->m_region_config_array[bin.m_region_cfg_index];
                    CHECK_EQUAL(config.m_chunk_size_shift, chunk.m_chunk_size_shift);
                    CHECK_EQUAL(config.m_item_cap_shift, chunk.m_item_cap_shift);
                    CHECK_EQUAL(config.m_region_size_shift, region.m_region_size_shift);
                    CHECK_EQUAL(config.m_chunk_size_shift, region.m_chunk_size_shift);
                }
                u32 chunks = 0;
                u32 regions = 0;
                bool previous_chunk = false;
                bool previous_region = false;
                for (u32 j = 0; j < i; ++j)
                {
                    const alloc_config_t& previous = s_test_configs[j];
                    previous_chunk |= previous.m_chunk_size_shift == config.m_chunk_size_shift &&
                                      previous.m_item_cap_shift == config.m_item_cap_shift;
                    previous_region |= previous.m_region_size_shift == config.m_region_size_shift &&
                                       previous.m_chunk_size_shift == config.m_chunk_size_shift;
                }
                if (!previous_chunk)
                {
                    CHECK_EQUAL(config.m_chunk_size_shift, a->m_chunk_config_array[next_chunk].m_chunk_size_shift);
                    CHECK_EQUAL(config.m_item_cap_shift, a->m_chunk_config_array[next_chunk].m_item_cap_shift);
                    ++next_chunk;
                }
                if (!previous_region)
                {
                    CHECK_EQUAL(config.m_region_size_shift, a->m_region_config_array[next_region].m_region_size_shift);
                    CHECK_EQUAL(config.m_chunk_size_shift, a->m_region_config_array[next_region].m_chunk_size_shift);
                    ++next_region;
                }
                for (u32 j = 0; j < a->m_num_chunk_configs; ++j)
                    if (a->m_chunk_config_array[j].m_chunk_size_shift == config.m_chunk_size_shift &&
                        a->m_chunk_config_array[j].m_item_cap_shift == config.m_item_cap_shift)
                        ++chunks;
                for (u32 j = 0; j < a->m_num_region_configs; ++j)
                    if (a->m_region_config_array[j].m_region_size_shift == config.m_region_size_shift &&
                        a->m_region_config_array[j].m_chunk_size_shift == config.m_chunk_size_shift)
                        ++regions;
                CHECK_EQUAL((u32)1, chunks);
                CHECK_EQUAL((u32)1, regions);
            }
            CHECK_EQUAL((u32)a->m_num_chunk_configs, next_chunk);
            CHECK_EQUAL((u32)a->m_num_region_configs, next_region);
            for (u32 i = 0; i < a->m_num_region_configs; ++i)
            {
                CHECK_EQUAL((u32)0xffffffff, a->m_active_o_region_per_region_index[i]);
                CHECK_EQUAL((u32)0xffffffff, a->m_unused_o_region_per_region_index[i]);
            }
            for (u32 i = 0; i < a->m_num_chunk_configs; ++i)
            {
                CHECK_EQUAL((u32)0xffffffff, a->m_empty_o_chunks_per_chunk_config_index[i]);
                CHECK_EQUAL((u32)0xffffffff, a->m_cached_o_chunks_per_chunk_config_index[i]);
                CHECK_EQUAL((u64)0, a->m_chunk_activity_per_chunk_config[i]);
            }
            for (u32 i = 0; i < a->m_num_bin_configs; ++i)
                CHECK_EQUAL((u32)0xffffffff, a->m_cached_o_blocks_per_bin_index[i]);
            for (u32 i = 0; i < cArenaTypeCount; ++i)
            {
                const arena_pool_t& pool = a->m_arenas[i];
                CHECK_TRUE(pool.m_base != nullptr);
                CHECK_EQUAL(slot_capacity, pool.m_capacity);
                CHECK_EQUAL((u32)0, pool.m_cursor);
                CHECK_EQUAL((u32)0, pool.m_committed_pages);
                CHECK_EQUAL((u32)0xffffffff, pool.m_free_list);
                CHECK_TRUE(pool.m_reserved_size >= (u64)pool.m_capacity * pool.m_allocation_size);
                CHECK_EQUAL((u64)0, pool.m_reserved_size % v_alloc_get_page_size());
            }

            shutdown(a);
            a = initialize_test((u64)1 << 24, slot_capacity);
            CHECK_TRUE(a != nullptr);
            if (a != nullptr)
                shutdown(a);
        }

        UNITTEST_TEST(configuration_presence_table_bounds)
        {
            alloc_config_t  configs[256] = {};
            chunk_config_t  chunks[256]  = {};
            region_config_t regions[256] = {};
            u8              presence[32 * 32];
            u8              chunk_count  = 0;
            u8              region_count = 0;

            configs[0].m_chunk_size_shift  = 31;
            configs[0].m_item_cap_shift    = 31;
            configs[0].m_region_size_shift = 31;
            CHECK_TRUE(ntest::build_chunk_configs(configs, 1, chunks, presence, chunk_count));
            CHECK_TRUE(ntest::build_region_configs(configs, 1, regions, presence, region_count));
            configs[0].m_chunk_size_shift = 32;
            CHECK_FALSE(ntest::build_chunk_configs(configs, 1, chunks, presence, chunk_count));
            CHECK_FALSE(ntest::build_region_configs(configs, 1, regions, presence, region_count));
            configs[0].m_chunk_size_shift = 0;
            configs[0].m_item_cap_shift   = 32;
            CHECK_FALSE(ntest::build_chunk_configs(configs, 1, chunks, presence, chunk_count));
            configs[0].m_item_cap_shift    = 0;
            configs[0].m_region_size_shift = 32;
            CHECK_FALSE(ntest::build_region_configs(configs, 1, regions, presence, region_count));

            for (u32 i = 0; i < 256; ++i)
            {
                configs[i].m_region_size_shift = 0;
                configs[i].m_chunk_size_shift  = (u8)(i / 32);
                configs[i].m_item_cap_shift    = (u8)(i % 32);
            }
            CHECK_TRUE(ntest::build_chunk_configs(configs, 255, chunks, presence, chunk_count));
            CHECK_EQUAL((u8)255, chunk_count);
            CHECK_FALSE(ntest::build_chunk_configs(configs, 256, chunks, presence, chunk_count));

            for (u32 i = 0; i < 256; ++i)
            {
                configs[i].m_region_size_shift = (u8)(i / 32);
                configs[i].m_chunk_size_shift  = (u8)(i % 32);
                configs[i].m_item_cap_shift    = 0;
            }
            CHECK_TRUE(ntest::build_region_configs(configs, 255, regions, presence, region_count));
            CHECK_EQUAL((u8)255, region_count);
            CHECK_FALSE(ntest::build_region_configs(configs, 256, regions, presence, region_count));
        }

        UNITTEST_TEST(validates_user_allocation_configs)
        {
            alloc_config_t configs[] = {{0, 24, 14, 10}, {1, 24, 14, 10}};
            CHECK_TRUE(validate_alloc_configs(configs, DARRAYSIZE(configs), 2));
            CHECK_FALSE(validate_alloc_configs(nullptr, 1, 2));
            CHECK_FALSE(validate_alloc_configs(configs, 0, 2));
            CHECK_FALSE(validate_alloc_configs(configs, DARRAYSIZE(configs), 3));

            configs[0].m_alloc_size_index = 1;
            CHECK_TRUE(validate_alloc_configs(configs, DARRAYSIZE(configs), 2));
            configs[0].m_alloc_size_index = 0;
            configs[1].m_alloc_size_index = 0;
            CHECK_FALSE(validate_alloc_configs(configs, DARRAYSIZE(configs), 2));
            configs[1].m_alloc_size_index = 2;
            CHECK_FALSE(validate_alloc_configs(configs, DARRAYSIZE(configs), 2));
        }

        UNITTEST_TEST(rejects_invalid_configuration_inputs)
        {
            alloc_config_t configs[114] = {{0, 24, 14, 11}, {1, 24, 14, 10}};
            const u64 size = (u64)1 << 24;
            CHECK_NULL(create_allocator(size, s_test_capacities, nullptr, 1, 8, 8, 2));
            CHECK_NULL(create_allocator(size, s_test_capacities, configs, 0, 8, 8, 2));
            CHECK_NULL(create_allocator(size, s_test_capacities, configs, 58, 8, 8, 2));
            CHECK_NULL(create_allocator(size, s_test_capacities, configs, 114, 8, 8, 4));
            CHECK_NULL(create_allocator(size, s_test_capacities, configs, 2, 16, 8, 2));
            CHECK_NULL(create_allocator(size, s_test_capacities, configs, 2, 8, 16, 2));
            CHECK_NULL(create_allocator(size, s_test_capacities, configs, 2, 8, 8, 3));
            configs[1].m_alloc_size_index = 0;
            CHECK_NULL(create_allocator(size, s_test_capacities, configs, 2, 8, 8, 2));
            configs[1].m_alloc_size_index = 2;
            CHECK_NULL(create_allocator(size, s_test_capacities, configs, 2, 8, 8, 2));
            configs[1].m_alloc_size_index = 1;
            configs[1].m_region_size_shift = 32;
            CHECK_NULL(create_allocator(size, s_test_capacities, configs, 2, 8, 8, 2));
            configs[1].m_region_size_shift = 24;
            configs[1].m_chunk_size_shift = 32;
            CHECK_NULL(create_allocator(size, s_test_capacities, configs, 2, 8, 8, 2));
            configs[1].m_chunk_size_shift = 14;
            configs[1].m_item_cap_shift = 32;
            CHECK_NULL(create_allocator(size, s_test_capacities, configs, 2, 8, 8, 2));
            configs[1].m_item_cap_shift = 13;
            CHECK_NULL(create_allocator(size, s_test_capacities, configs, 2, 8, 8, 2));
            configs[1].m_item_cap_shift = 10;
            configs[1].m_region_size_shift = 23;
            CHECK_NULL(create_allocator(size, s_test_capacities, configs, 2, 8, 8, 2));
            configs[1].m_region_size_shift = 24;
            configs[1].m_chunk_size_shift = v_alloc_get_page_size_shift() - 1;
            CHECK_NULL(create_allocator(size, s_test_capacities, configs, 2, 8, 8, 2));
            configs[1].m_chunk_size_shift = 25;
            CHECK_NULL(create_allocator(size, s_test_capacities, configs, 2, 8, 8, 2));
            configs[1].m_region_size_shift = 28;
            configs[1].m_chunk_size_shift = 16;
            CHECK_NULL(create_allocator(size, s_test_capacities, configs, 2, 8, 8, 2));
        }

        UNITTEST_TEST(bin_configuration_redirects_to_same_or_larger_class)
        {
            alloc_config_t configs[9];
            for (u32 i = 0; i < DARRAYSIZE(configs); ++i)
                configs[i] = {(u8)i, 24, 14, 10};

            configs[5].m_alloc_size_index = 6;
            configs[6].m_region_size_shift = 25;
            configs[6].m_chunk_size_shift = 15;
            configs[6].m_item_cap_shift = 7;

            configs[7].m_alloc_size_index = 8;
            configs[8].m_region_size_shift = 26;
            configs[8].m_chunk_size_shift = 16;
            configs[8].m_item_cap_shift = 6;

            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, configs, DARRAYSIZE(configs), 8, 8, 4);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            const bin_config_t& bin20 = a->m_bin_config_array[5];
            const bin_config_t& bin24 = a->m_bin_config_array[6];
            const bin_config_t& bin28 = a->m_bin_config_array[7];
            const bin_config_t& bin32 = a->m_bin_config_array[8];
            CHECK_EQUAL(bin24.m_chunk_cfg_index, bin20.m_chunk_cfg_index);
            CHECK_EQUAL(bin24.m_region_cfg_index, bin20.m_region_cfg_index);
            CHECK_EQUAL((u8)15, a->m_chunk_config_array[bin20.m_chunk_cfg_index].m_chunk_size_shift);
            CHECK_EQUAL((u8)7, a->m_chunk_config_array[bin20.m_chunk_cfg_index].m_item_cap_shift);
            CHECK_EQUAL((u8)25, a->m_region_config_array[bin20.m_region_cfg_index].m_region_size_shift);
            CHECK_EQUAL((u8)15, a->m_region_config_array[bin20.m_region_cfg_index].m_chunk_size_shift);
            CHECK_EQUAL((u32)24, a->m_bin_config_array[5].m_item_size);
            CHECK_EQUAL((u32)128, a->m_bin_config_array[5].m_item_capacity);

            CHECK_EQUAL(bin32.m_chunk_cfg_index, bin28.m_chunk_cfg_index);
            CHECK_EQUAL(bin32.m_region_cfg_index, bin28.m_region_cfg_index);
            CHECK_EQUAL((u8)16, a->m_chunk_config_array[bin28.m_chunk_cfg_index].m_chunk_size_shift);
            CHECK_EQUAL((u8)6, a->m_chunk_config_array[bin28.m_chunk_cfg_index].m_item_cap_shift);
            CHECK_EQUAL((u8)26, a->m_region_config_array[bin28.m_region_cfg_index].m_region_size_shift);
            CHECK_EQUAL((u8)16, a->m_region_config_array[bin28.m_region_cfg_index].m_chunk_size_shift);
            CHECK_EQUAL((u32)32, a->m_bin_config_array[7].m_item_size);
            CHECK_EQUAL((u32)64, a->m_bin_config_array[7].m_item_capacity);
            shutdown(a);
        }

        UNITTEST_TEST(rejects_item_sizes_larger_than_configured_slots)
        {
            alloc_config_t configs[46];
            for (u32 i = 0; i < DARRAYSIZE(configs); ++i)
                configs[i] = {(u8)i, 24, 14, 12};

            for (u32 D = 2; D <= 4; D += 2)
            {
                const u32 boundary_index = 11 * D;
                allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, configs, boundary_index + 1, 8, 8, D);
                CHECK_TRUE(a != nullptr);
                if (a != nullptr)
                {
                    CHECK_EQUAL((u32)1 << 14, a->m_bin_config_array[boundary_index].m_item_size);
                    CHECK_EQUAL((u32)1, a->m_bin_config_array[boundary_index].m_item_capacity);
                    shutdown(a);
                }

                CHECK_NULL(create_allocator((u64)1 << 24, s_test_capacities, configs, boundary_index + 2, 8, 8, D));
                configs[boundary_index + 1].m_chunk_size_shift = 15;
                a = create_allocator((u64)1 << 24, s_test_capacities, configs, boundary_index + 2, 8, 8, D);
                CHECK_TRUE(a != nullptr);
                if (a != nullptr)
                {
                    CHECK_EQUAL((u32)((1 << 14) + (1 << 14) / D), a->m_bin_config_array[boundary_index + 1].m_item_size);
                    CHECK_EQUAL((u32)1, a->m_bin_config_array[boundary_index + 1].m_item_capacity);
                    shutdown(a);
                }
                configs[boundary_index + 1].m_chunk_size_shift = 14;
            }
        }

        UNITTEST_TEST(bin_capacity_supports_maximum_bitmap_size)
        {
            const alloc_config_t config[] = {{0, 24, 15, 12}};
            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, config, 1, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            CHECK_EQUAL((u16)4096, a->m_bin_config_array[0].m_item_capacity);
            region_t* region = ntest::create_region(a, a->m_bin_config_array[0].m_region_cfg_index);
            CHECK_TRUE(region != nullptr);
            if (region != nullptr)
            {
                chunk_t* chunk = ntest::create_chunk(a, region, 0);
                CHECK_TRUE(chunk != nullptr);
                if (chunk != nullptr)
                    CHECK_EQUAL((u16)4096, chunk->m_item_capacity);
            }
            shutdown(a);
        }

        UNITTEST_TEST(size_classes_and_caller_owned_input)
        {
            alloc_config_t configs[113];
            for (u32 i = 0; i < DARRAYSIZE(configs); ++i)
                configs[i] = {(u8)i, 31, 31, 11};

            for (u32 D = 2; D <= 4; D += 2)
            {
                const u32 count = D * 28 + 1;
                allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, configs, count, 8, 8, D);
                CHECK_TRUE(a != nullptr);
                if (a == nullptr)
                    continue;

                CHECK_TRUE(ntest::get_bin_config_for_size(a, 1) == &a->m_bin_config_array[0]);
                CHECK_TRUE(ntest::get_bin_config_for_size(a, 8) == &a->m_bin_config_array[0]);
                CHECK_TRUE(ntest::get_bin_config_for_size(a, 9) == &a->m_bin_config_array[D]);
                CHECK_TRUE(ntest::get_bin_config_for_size(a, 17) == &a->m_bin_config_array[D + D / 2]);
                CHECK_TRUE(ntest::get_bin_config_for_size(a, ((u32)1 << 31) - 1) == &a->m_bin_config_array[count - 1]);
                CHECK_TRUE(ntest::get_bin_config_for_size(a, (u32)1 << 31) == &a->m_bin_config_array[count - 1]);
                CHECK_TRUE(ntest::get_bin_config_for_size(a, ((u32)1 << 31) + 1) == nullptr);
                CHECK_EQUAL((u32)1 << 31, a->m_bin_config_array[count - 1].m_item_size);
                CHECK_EQUAL((u32)1, a->m_bin_config_array[count - 1].m_item_capacity);
                CHECK_TRUE(ntest::get_bin_config_for_size(a, 0xffffffffu) == nullptr);
                CHECK_TRUE(ntest::get_bin_config_for_size(a, 0) == nullptr);
                configs[0].m_item_cap_shift = 7;
                CHECK_EQUAL((u8)11, a->m_chunk_config_array[a->m_bin_config_array[0].m_chunk_cfg_index].m_item_cap_shift);
                configs[0].m_item_cap_shift = 11;
                shutdown(a);
            }

            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, configs, 1, 8, 8, 4);
            CHECK_TRUE(a != nullptr);
            if (a != nullptr)
            {
                CHECK_TRUE(ntest::get_bin_config_for_size(a, 8) == &a->m_bin_config_array[0]);
                CHECK_TRUE(ntest::get_bin_config_for_size(a, 9) == nullptr);
                shutdown(a);
            }
        }

        UNITTEST_TEST(size_class_boundaries)
        {
            alloc_config_t configs[113];
            for (u32 i = 0; i < DARRAYSIZE(configs); ++i)
                configs[i] = {(u8)i, 31, 31, 11};

            for (u32 D = 2; D <= 4; D += 2)
            {
                allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, configs, D * 28 + 1, 8, 8, D);
                CHECK_TRUE(a != nullptr);
                if (a == nullptr)
                    continue;

                for (u32 i = 0; i < a->m_num_bin_configs; ++i)
                {
                    const u32 exponent = 3 + i / D;
                    const u64 base = (u64)1 << exponent;
                    const u64 boundary = base + (base / D) * (i % D);
                    CHECK_EQUAL((u32)((boundary + 7) & ~(u64)7), a->m_bin_config_array[i].m_item_size);
                    for (s32 delta = -8; delta <= 8; ++delta)
                    {
                        const u64 candidate = boundary + delta;
                        if (candidate == 0 || candidate > 0xffffffffu)
                            continue;
                        const u32 request = (u32)candidate;
                        CHECK_TRUE(ntest::get_bin_config_for_size(a, request) == reference_bin(a, request));
                    }
                }
                CHECK_TRUE(ntest::get_bin_config_for_size(a, 0) == nullptr);
                CHECK_TRUE(ntest::get_bin_config_for_size(a, 0xffffffffu) == nullptr);
                shutdown(a);
            }
        }

        UNITTEST_TEST(configuration_commit_grows_for_large_lookup)
        {
            if (sizeof(uint_t) < sizeof(u64))
                return;

            const u64   page_size      = v_alloc_get_page_size();
            const u64   config_arrays  = 256 * (sizeof(chunk_config_t) + sizeof(region_config_t) + sizeof(bin_config_t));
            const u64   initial_commit = (sizeof(allocator_t) + config_arrays + cArenaTypeCount * sizeof(arena_pool_t) + 32 * 32 + page_size - 1) & ~(page_size - 1);
            const u64   lookup_count   = initial_commit / sizeof(u32) + 1;
            allocator_t* a = initialize_test(lookup_count << 24, 8192);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            CHECK_TRUE((byte*)(a->m_o_region_lookup_array + lookup_count) > a->m_config_memory_base + initial_commit);
            CHECK_EQUAL((u32)0xffffffff, a->m_o_region_lookup_array[0]);
            CHECK_EQUAL((u32)0xffffffff, a->m_o_region_lookup_array[lookup_count - 1]);
            shutdown(a);
        }

        UNITTEST_TEST(maximum_bins_with_distinct_configurations)
        {
            alloc_config_t configs[113];
            for (u32 i = 0; i < DARRAYSIZE(configs); ++i)
            {
                const u8 region_shift = i < 80 ? (u8)(24 + i / 10) : 31;
                const u8 chunk_shift = i < 80 ? (u8)(region_shift - 9 + i % 10) : 31;
                configs[i] = {(u8)i, region_shift, chunk_shift, (u8)(i / 80)};
            }

            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, configs, DARRAYSIZE(configs), 8, 8, 4);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            CHECK_EQUAL((u16)80, a->m_num_region_configs);
            for (u32 i = 0; i < DARRAYSIZE(configs); ++i)
            {
                const bin_config_t& bin = a->m_bin_config_array[i];
                CHECK_EQUAL(configs[i].m_chunk_size_shift, a->m_chunk_config_array[bin.m_chunk_cfg_index].m_chunk_size_shift);
                CHECK_EQUAL(configs[i].m_item_cap_shift, a->m_chunk_config_array[bin.m_chunk_cfg_index].m_item_cap_shift);
                CHECK_EQUAL(configs[i].m_region_size_shift, a->m_region_config_array[bin.m_region_cfg_index].m_region_size_shift);
                CHECK_EQUAL(configs[i].m_chunk_size_shift, a->m_region_config_array[bin.m_region_cfg_index].m_chunk_size_shift);
            }
            shutdown(a);
        }

        UNITTEST_TEST(creates_regions_and_maps_managed_ranges)
        {
            allocator_t* a = initialize_test((u64)4 << 24, 8192);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            const u8 small_config = a->m_bin_config_array[0].m_region_cfg_index;
            const u8 large_config = a->m_bin_config_array[7].m_region_cfg_index;
            region_t* first = ntest::create_region(a, small_config);
            region_t* large = ntest::create_region(a, large_config);
            region_t* last = ntest::create_region(a, small_config);
            CHECK_TRUE(first != nullptr && large != nullptr && last != nullptr);
            if (first != nullptr && large != nullptr && last != nullptr)
            {
                const u32 first_offset = ref_for(a, first);
                const u32 large_offset = ref_for(a, large);
                const u32 last_offset = ref_for(a, last);
                CHECK_EQUAL((u16)0, region_info_for(a, first).m_lookup_index);
                CHECK_EQUAL((u16)1, region_info_for(a, large).m_lookup_index);
                CHECK_EQUAL((u16)3, region_info_for(a, last).m_lookup_index);
                CHECK_EQUAL((u32)4, a->m_next_region_index);
                CHECK_EQUAL(first_offset, a->m_o_region_lookup_array[0]);
                CHECK_EQUAL(large_offset, a->m_o_region_lookup_array[1]);
                CHECK_EQUAL(large_offset, a->m_o_region_lookup_array[2]);
                CHECK_EQUAL(last_offset, a->m_o_region_lookup_array[3]);
                CHECK_EQUAL((u32)cArenaTypeNode, pool_type(a, node_at(a, first->m_o_node)));
                CHECK_EQUAL(first_offset, node_at(a, first->m_o_node)->m_o_object);
                CHECK_EQUAL((u8)cNodeObjectRegion, region_info_for(a, first).m_object_kind);
                CHECK_EQUAL(last->m_o_node, a->m_active_o_region_per_region_index[small_config]);
                CHECK_EQUAL(first->m_o_node, node_at(a, last->m_o_node)->m_o_next);
                CHECK_EQUAL(large->m_o_node, a->m_active_o_region_per_region_index[large_config]);
                CHECK_EQUAL((u32)0xffffffff, node_at(a, large->m_o_node)->m_o_next);
                CHECK_TRUE((byte*)first == pool_base(a, pool_for(a, first)));
                CHECK_EQUAL(small_config, region_info_for(a, first).m_region_cfg_index);
                CHECK_EQUAL((u16)1024, first->m_capacity);
                CHECK_EQUAL((u16)32, large->m_capacity);
                CHECK_EQUAL((u16)0, first->m_count);
                CHECK_EQUAL((u16)0, first->m_free_slot_index);
                CHECK_EQUAL((u16)0xffff, first->m_free_list);
                CHECK_TRUE(ntest::create_region(a, small_config) == nullptr);
                CHECK_EQUAL((u32)4, a->m_next_region_index);
            }
            shutdown(a);
        }

        UNITTEST_TEST(active_region_list_push_pop)
        {
            allocator_t* a = initialize_test((u64)4 << 24, 8192);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            const u8 small_config = a->m_bin_config_array[0].m_region_cfg_index;
            const u8 large_config = a->m_bin_config_array[7].m_region_cfg_index;
            CHECK_TRUE(ntest::pop_active_region(a, small_config) == nullptr);
            region_t* first = ntest::create_region(a, small_config);
            region_t* other = first == nullptr ? nullptr : ntest::create_region(a, large_config);
            region_t* second = other == nullptr ? nullptr : ntest::create_region(a, small_config);
            CHECK_TRUE(second != nullptr);
            if (second != nullptr)
            {
                CHECK_TRUE(ntest::pop_active_region(a, small_config) == second);
                CHECK_TRUE(ntest::pop_active_region(a, large_config) == other);
                CHECK_TRUE(ntest::pop_active_region(a, large_config) == nullptr);
                CHECK_TRUE(ntest::pop_active_region(a, small_config) == first);
                CHECK_TRUE(ntest::pop_active_region(a, small_config) == nullptr);
                ntest::push_active_region(a, first);
                ntest::push_active_region(a, second);
                ntest::push_active_region(a, other);
                CHECK_TRUE(ntest::pop_active_region(a, small_config) == second);
                CHECK_TRUE(ntest::pop_active_region(a, small_config) == first);
                CHECK_TRUE(ntest::pop_active_region(a, small_config) == nullptr);
                CHECK_TRUE(ntest::pop_active_region(a, large_config) == other);
                CHECK_TRUE(ntest::pop_active_region(a, large_config) == nullptr);
                CHECK_EQUAL((u16)0, first->m_count);
                CHECK_EQUAL((u16)0, second->m_count);
                CHECK_EQUAL((u16)0, other->m_count);
            }
            shutdown(a);
        }

        UNITTEST_TEST(region_slot_capacity_limits)
        {
            const alloc_config_t configs[] = {{0, 24, 24, 0}, {1, 25, 14, 0}};
            allocator_t* a = create_allocator((u64)3 << 24, s_test_capacities, configs, 2, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            region_t* single = ntest::create_region(a, a->m_bin_config_array[0].m_region_cfg_index);
            region_t* maximum = ntest::create_region(a, a->m_bin_config_array[1].m_region_cfg_index);
            CHECK_TRUE(single != nullptr && maximum != nullptr);
            if (single != nullptr && maximum != nullptr)
            {
                CHECK_EQUAL((u16)1, single->m_capacity);
                CHECK_EQUAL((u16)2048, maximum->m_capacity);
            }
            shutdown(a);
        }

        UNITTEST_TEST(region_slot_pop_reports_exhaustion_and_reuses_slots)
        {
            const alloc_config_t config[] = {{0, 24, 23, 0}};
            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, config, 1, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            region_t* region = ntest::create_region(a, 0);
            CHECK_TRUE(region != nullptr);
            if (region != nullptr)
            {
                u32* slots = (u32*)(ref_at(a, region->m_o_array));
                slots[0] = 0x12345678;
                slots[1] = 0xabcdef01;
                CHECK_EQUAL((s32)0, ntest::pop_region_slot(a, region));
                CHECK_EQUAL((s32)1, ntest::pop_region_slot(a, region));
                CHECK_EQUAL((s32)-1, ntest::pop_region_slot(a, region));
                CHECK_EQUAL((s32)-1, ntest::pop_region_slot(a, region));
                CHECK_EQUAL((u16)2, region->m_free_slot_index);
                CHECK_EQUAL((u32)0x12345678, slots[0]);
                CHECK_EQUAL((u32)0xabcdef01, slots[1]);
                ntest::push_region_slot(a, region, 0);
                ntest::push_region_slot(a, region, 1);
                CHECK_EQUAL((s32)1, ntest::pop_region_slot(a, region));
                CHECK_EQUAL((s32)0, ntest::pop_region_slot(a, region));
                CHECK_EQUAL((s32)-1, ntest::pop_region_slot(a, region));
                CHECK_EQUAL((u16)2, region->m_free_slot_index);
                CHECK_EQUAL((u16)0xffff, region->m_free_list);
                CHECK_EQUAL((u16)0, region->m_count);
                CHECK_EQUAL((u16)2, region->m_free_slot_index);
                CHECK_EQUAL((u32)0xffffffff, a->m_active_o_chunks_per_bin_index[0]);
            }
            shutdown(a);
        }

        UNITTEST_TEST(region_creation_leaves_virgin_slots_untouched)
        {
            allocator_t* a = initialize_test((u64)1 << 24, 8192);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            void* keep = ntest::arena_pool_allocate(a, cArenaTypeArray4096B);
            u32* slots = (u32*)ntest::arena_pool_allocate(a, cArenaTypeArray4096B);
            CHECK_TRUE(slots != nullptr);
            if (slots != nullptr)
            {
                for (u32 i = 0; i < 1024; ++i)
                    slots[i] = i;
                free_test_item(a, slots);

                region_t* region = ntest::create_region(a, a->m_bin_config_array[0].m_region_cfg_index);
                CHECK_TRUE(region != nullptr);
                if (region != nullptr)
                {
                    u32* region_slots = (u32*)(ref_at(a, region->m_o_array));
                    CHECK_TRUE(region_slots == slots);
                    CHECK_EQUAL((u16)0, region->m_free_slot_index);
                    CHECK_EQUAL((u32)0xffffffff, region_slots[0]);
                    for (u32 i = 1; i < region->m_capacity; ++i)
                        CHECK_EQUAL(i, region_slots[i]);
                }
            }
            if (keep != nullptr)
                free_test_item(a, keep);
            shutdown(a);
        }

        UNITTEST_TEST(region_creation_rolls_back_on_metadata_exhaustion)
        {
            allocator_t* a = initialize_test((u64)1 << 24, 8192);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            const u8 config = a->m_bin_config_array[0].m_region_cfg_index;
            void* keep = ntest::arena_pool_allocate(a, cArenaTypeRegion);
            arena_pool_t& exhausted = a->m_arenas[cArenaTypeRegion];
            const u32 saved = exhausted.m_capacity;
            exhausted.m_capacity = exhausted.m_cursor;
            test_panic_scope_t panic_scope;
#ifndef _NO_EXCEPTIONS
            CHECK_THROW(ntest::create_region(a, config), test_panic_exception_t);
#else
            CHECK_TRUE(ntest::create_region(a, config) == nullptr);
            CHECK_EQUAL((u32)1, panic_scope.m_handler.m_calls);
#endif
            CHECK_EQUAL((u32)0, a->m_next_region_index);
            CHECK_EQUAL((u32)0xffffffff, a->m_o_region_lookup_array[0]);
            CHECK_EQUAL((u32)0xffffffff, a->m_active_o_region_per_region_index[config]);
            exhausted.m_capacity = saved;
            region_t* region = ntest::create_region(a, config);
            CHECK_TRUE(region != nullptr);
            if (keep != nullptr)
                free_test_item(a, keep);
            shutdown(a);
        }

        UNITTEST_TEST(region_creation_releases_metadata_when_slot_array_is_full)
        {
            const alloc_config_t config[] = {{0, 24, 23, 0}};
            u32 capacities[cArenaTypeCount];
            for (u32 i = 0; i < cArenaTypeCount; ++i)
                capacities[i] = 1;
            allocator_t* a = create_allocator((u64)1 << 24, capacities, config, 1, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            void* slots = ntest::arena_pool_allocate(a, cArenaTypeArray8B);
            CHECK_TRUE(slots != nullptr);
            CHECK_NULL(ntest::create_region(a, 0));
            CHECK_EQUAL((u32)0, a->m_arenas[cArenaTypeRegion].m_count);
            CHECK_EQUAL((u32)0, a->m_arenas[cArenaTypeNode].m_count);
            CHECK_EQUAL((u32)0, a->m_next_region_index);
            CHECK_EQUAL((u32)0xffffffff, a->m_o_region_lookup_array[0]);
            ntest::arena_pool_free(a, cArenaTypeArray8B, slots);
            CHECK_TRUE(ntest::create_region(a, 0) != nullptr);
            shutdown(a);
        }

        UNITTEST_TEST(creates_chunks_and_blocks_in_active_region)
        {
            const alloc_config_t configs[] = {{0, 24, 23, 7}, {1, 24, 23, 6}};
            allocator_t* a = create_allocator((u64)2 << 24, s_test_capacities, configs, 2, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            const u8 config = a->m_bin_config_array[0].m_region_cfg_index;
            region_t* older = ntest::create_region(a, config);
            region_t* region = ntest::create_region(a, config);
            CHECK_TRUE(older != nullptr && region != nullptr);
            if (older != nullptr && region != nullptr)
            {
                void* keep = ntest::arena_pool_allocate(a, cArenaTypeArray16B);
                u64* recycled = (u64*)ntest::arena_pool_allocate(a, cArenaTypeArray16B);
                CHECK_TRUE(recycled != nullptr);
                if (recycled != nullptr)
                {
                    recycled[1] = 0x123456789abcdef0ull;
                    free_test_item(a, recycled);
                    chunk_t* chunk = ntest::create_chunk(a, region, 0);
                    CHECK_TRUE(chunk != nullptr);
                    if (chunk != nullptr)
                    {
                        const u32 chunk_offset = ref_for(a, chunk);
                        const u32 region_offset = ref_for(a, region);
                        u32* slots = (u32*)(ref_at(a, region->m_o_array));
                        CHECK_TRUE((byte*)chunk == pool_base(a, pool_for(a, chunk)));
                        chunk_t* info = chunk;
                        CHECK_EQUAL((u8)0, chunk_info_for(a, chunk).m_bin_index);
                        CHECK_EQUAL((u16)0, chunk_info_for(a, chunk).m_slot_index);
                        CHECK_EQUAL((u8)cNodeObjectChunk, chunk_info_for(a, chunk).m_object_kind);
                        CHECK_EQUAL((u16)0, info->m_item_count);
                        CHECK_EQUAL((u16)0, info->m_item_free_index);
                        CHECK_EQUAL((u16)8, info->m_item_size);
                        CHECK_EQUAL((u16)128, info->m_item_capacity);
                        CHECK_EQUAL((u64)0, info->m_bin0);
                        CHECK_TRUE(ref_at(a, info->m_o_bin1) == (byte*)recycled);
                        CHECK_EQUAL((u64)0x123456789abcdef0ull, recycled[1]);
                        CHECK_TRUE(chunk->m_o_tags != 0xffffffffu);
                        CHECK_EQUAL(region_offset, chunk->m_o_region);
                        CHECK_EQUAL((u32)0xffffffff, node_at(a, chunk->m_o_node)->m_o_next);
                        CHECK_EQUAL((u32)cArenaTypeNode, pool_type(a, node_at(a, chunk->m_o_node)));
                        CHECK_EQUAL(chunk_offset, node_at(a, chunk->m_o_node)->m_o_object);
                        CHECK_EQUAL(chunk_offset, slots[0]);
                        CHECK_EQUAL((u32)cArenaTypeChunk, slots[0] >> 24);
                        CHECK_EQUAL((u32)0xffffffff, a->m_active_o_chunks_per_bin_index[0]);
                        CHECK_EQUAL(chunk->m_o_node, a->m_empty_o_chunks_per_chunk_config_index[0]);
                        CHECK_EQUAL((u16)1, region->m_count);
                        CHECK_EQUAL((u16)1, region->m_free_slot_index);

                        void* item = ntest::allocate_chunk_item(a, chunk);
                        CHECK_TRUE(item != nullptr);
                        CHECK_EQUAL((u32)1, bin_stats_for(a, 0)->m_chunk_allocations_since_maintenance);
                        chunk_t* resolved_chunk = nullptr;
                        block_t* resolved_block = nullptr;
                        if (item != nullptr)
                        {
                            CHECK_TRUE(ntest::get_chunk_or_block_from_pointer(a, item, resolved_chunk, resolved_block));
                            CHECK_TRUE(resolved_chunk == chunk);
                            CHECK_TRUE(resolved_block == nullptr);
                            ntest::maintain(a, (u32)1 << 23);
                            CHECK_EQUAL((u32)1, bin_stats_for(a, 0)->m_chunk_allocations_last_maintenance);
                            CHECK_TRUE(ntest::get_chunk_or_block_from_pointer(a, (byte*)item + 1, resolved_chunk, resolved_block));
                            CHECK_TRUE(resolved_chunk == chunk);
                            ntest::free_chunk_item(a, chunk, item);
                            CHECK_TRUE(ntest::get_chunk_or_block_from_pointer(a, item, resolved_chunk, resolved_block));
                            CHECK_TRUE(resolved_chunk == chunk);
                            CHECK_EQUAL(chunk->m_o_node, a->m_empty_o_chunks_per_chunk_config_index[a->m_bin_config_array[0].m_chunk_cfg_index]);
                            CHECK_EQUAL((u32)0, chunk_cache_stats_for(a, a->m_bin_config_array[0].m_chunk_cfg_index)->m_cached_bytes);
                        }
                        CHECK_FALSE(ntest::get_chunk_or_block_from_pointer(a, a->m_memory_base, resolved_chunk, resolved_block));

                        block_t* block = ntest::create_block(a, region, 1);
                        CHECK_TRUE(block != nullptr);
                        if (block != nullptr)
                        {
                            CHECK_TRUE((byte*)block == pool_base(a, pool_for(a, block)));
                            CHECK_EQUAL((u8)1, block_info_for(a, block).m_bin_index);
                            CHECK_EQUAL((u16)1, block_info_for(a, block).m_slot_index);
                            CHECK_EQUAL((u8)cNodeObjectBlock, block_info_for(a, block).m_object_kind);
                            CHECK_EQUAL((u32)1, block->m_pages);
                            CHECK_EQUAL(region_offset, block->m_o_region);
                            CHECK_EQUAL((u32)cArenaTypeNode, pool_type(a, node_at(a, block->m_o_node)));
                            CHECK_EQUAL(ref_for(a, block), node_at(a, block->m_o_node)->m_o_object);
                            CHECK_EQUAL(ref_for(a, block), slots[1]);
                            CHECK_EQUAL((u32)cArenaTypeBlock, slots[1] >> 24);
                            CHECK_EQUAL((u32)cArenaTypeRegion, pool_type(a, region));
                            CHECK_EQUAL((u16)2, region->m_count);
                            byte* block_address = a->m_memory_base + ((u64)region_info_for(a, region).m_lookup_index << a->m_min_region_sizeshift) + ((u64)block_info_for(a, block).m_slot_index << a->m_region_config_array[config].m_chunk_size_shift);
                            CHECK_TRUE(ntest::get_chunk_or_block_from_pointer(a, block_address, resolved_chunk, resolved_block));
                            CHECK_TRUE(resolved_chunk == nullptr);
                            CHECK_TRUE(resolved_block == block);
                            const u32 page_size = v_alloc_get_page_size();
                            CHECK_TRUE(ntest::get_chunk_or_block_from_pointer(a, block_address + page_size - 1, resolved_chunk, resolved_block));
                            CHECK_TRUE(resolved_block == block);
                            CHECK_FALSE(ntest::get_chunk_or_block_from_pointer(a, block_address + page_size, resolved_chunk, resolved_block));
                            CHECK_TRUE(resolved_chunk == nullptr && resolved_block == nullptr);
                            CHECK_EQUAL(older->m_o_node, a->m_active_o_region_per_region_index[config]);
                        }
                    }
                }

                chunk_t* small = ntest::create_chunk(a, older, 1);
                CHECK_TRUE(small != nullptr);
                if (small != nullptr)
                    CHECK_EQUAL((u32)0xffffffff, small->m_o_bin1);
                if (keep != nullptr)
                    free_test_item(a, keep);
            }
            shutdown(a);
        }

        UNITTEST_TEST(chunk_creation_panics_when_bitmap_pool_is_full)
        {
            const alloc_config_t config[] = {{0, 24, 23, 7}};
            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, config, 1, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            region_t* region = ntest::create_region(a, 0);
            CHECK_TRUE(region != nullptr);
            if (region != nullptr)
            {
                arena_pool_t& exhausted = a->m_arenas[cArenaTypeArray16B];
                const u32 saved = exhausted.m_capacity;
                exhausted.m_capacity = exhausted.m_cursor;
                test_panic_scope_t panic_scope;
#ifndef _NO_EXCEPTIONS
                CHECK_THROW(ntest::create_chunk(a, region, 0), test_panic_exception_t);
#else
                CHECK_TRUE(ntest::create_chunk(a, region, 0) == nullptr);
                CHECK_EQUAL((u32)1, panic_scope.m_handler.m_calls);
#endif
                CHECK_EQUAL((u16)0, region->m_count);
                CHECK_EQUAL((u16)0, region->m_free_slot_index);
                CHECK_EQUAL((u32)0xffffffff, a->m_active_o_chunks_per_bin_index[0]);
                CHECK_EQUAL((u32)0, a->m_arenas[cArenaTypeChunk].m_count);
                CHECK_EQUAL((u32)1, a->m_arenas[cArenaTypeNode].m_count);
                exhausted.m_capacity = saved;
            }
            shutdown(a);
        }

        UNITTEST_TEST(chunk_creation_fails_when_chunk_pool_is_full)
        {
            const alloc_config_t config[] = {{0, 24, 23, 6}};
            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, config, 1, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            region_t* region = ntest::create_region(a, 0);
            CHECK_TRUE(region != nullptr);
            if (region != nullptr)
            {
                arena_pool_t& exhausted = a->m_arenas[cArenaTypeChunk];
                const u32 saved = exhausted.m_capacity;
                exhausted.m_capacity = exhausted.m_cursor;
                test_panic_scope_t panic_scope;
#ifndef _NO_EXCEPTIONS
                CHECK_THROW(ntest::create_chunk(a, region, 0), test_panic_exception_t);
#else
                CHECK_TRUE(ntest::create_chunk(a, region, 0) == nullptr);
                CHECK_EQUAL((u32)1, panic_scope.m_handler.m_calls);
#endif
                CHECK_EQUAL((u16)0, region->m_count);
                CHECK_EQUAL((u16)0, region->m_free_slot_index);
                CHECK_EQUAL((u32)0xffffffff, a->m_active_o_chunks_per_bin_index[0]);
                exhausted.m_capacity = saved;
                block_t* block = ntest::create_block(a, region, 0);
                CHECK_TRUE(block != nullptr);
                if (block != nullptr)
                {
                    CHECK_TRUE((byte*)block == pool_base(a, pool_for(a, block)));
                    CHECK_TRUE(ntest::free_block(a, block));
                }
                chunk_t* chunk = ntest::create_chunk(a, region, 0);
                CHECK_TRUE(chunk != nullptr);
            }
            shutdown(a);
        }

        UNITTEST_TEST(creation_reuses_a_freed_region_slot)
        {
            const alloc_config_t config[] = {{0, 24, 23, 6}};
            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, config, 1, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            region_t* region = ntest::create_region(a, 0);
            CHECK_TRUE(region != nullptr);
            if (region != nullptr)
            {
                u32* slots = (u32*)(ref_at(a, region->m_o_array));
                region->m_free_slot_index = 1;
                region->m_free_list = 0;
                slots[0] = 0xffffu;
                block_t* block = ntest::create_block(a, region, 0);
                CHECK_TRUE(block != nullptr);
                if (block != nullptr)
                {
                    CHECK_EQUAL((u16)0, block_info_for(a, block).m_slot_index);
                    CHECK_EQUAL((u16)1, region->m_free_slot_index);
                    CHECK_EQUAL((u16)0xffff, region->m_free_list);
                    CHECK_EQUAL((u16)1, region->m_count);
                    CHECK_EQUAL(ref_for(a, block), slots[0]);
                }
            }
            shutdown(a);
        }

        UNITTEST_TEST(freeing_blocks_reactivates_full_region_and_reuses_slots)
        {
            const alloc_config_t config[] = {{0, 24, 23, 6}};
            allocator_t* a = create_allocator((u64)2 << 24, s_test_capacities, config, 1, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            region_t* older = ntest::create_region(a, 0);
            region_t* region = ntest::create_region(a, 0);
            CHECK_TRUE(older != nullptr && region != nullptr);
            if (older != nullptr && region != nullptr)
            {
                block_t* first = ntest::create_block(a, region, 0);
                block_t* second = ntest::create_block(a, region, 0);
                CHECK_TRUE(first != nullptr && second != nullptr);
                if (first != nullptr && second != nullptr)
                {
                    CHECK_EQUAL((u16)sizeof(block_t), pool_for(a, first).m_allocation_size);
                    CHECK_TRUE((byte*)first == pool_base(a, pool_for(a, first)));
                    CHECK_TRUE((byte*)second == (byte*)first + sizeof(block_t));
                    CHECK_EQUAL((uint_t)(sizeof(block_t) & 7), (uint_t)second & 7);
                    u32* slots = (u32*)(ref_at(a, region->m_o_array));
                    const u32 region_offset = ref_for(a, region);
                    CHECK_EQUAL(older->m_o_node, a->m_active_o_region_per_region_index[0]);
                    CHECK_TRUE(ntest::free_block(a, first));
                    CHECK_EQUAL((u16)1, region->m_count);
                    CHECK_EQUAL((u16)0, region->m_free_list);
                    CHECK_EQUAL((u32)0xff00ffff, slots[0]);
                    CHECK_EQUAL(region->m_o_node, a->m_active_o_region_per_region_index[0]);
                    CHECK_EQUAL(older->m_o_node, node_at(a, region->m_o_node)->m_o_next);
                    CHECK_TRUE(ntest::free_block(a, second));
                    CHECK_EQUAL((u16)0, region->m_count);
                    CHECK_EQUAL((u16)1, region->m_free_list);
                    CHECK_EQUAL((u32)0xff000000, slots[1]);
                    CHECK_EQUAL(region->m_o_node, a->m_active_o_region_per_region_index[0]);
                    CHECK_EQUAL(older->m_o_node, node_at(a, region->m_o_node)->m_o_next);
                    CHECK_EQUAL(region_offset, a->m_o_region_lookup_array[1]);

                    block_t* reused_second = ntest::create_block(a, region, 0);
                    block_t* reused_first = ntest::create_block(a, region, 0);
                    CHECK_TRUE(reused_second == second && reused_first == first);
                    if (reused_second != nullptr && reused_first != nullptr)
                    {
                        CHECK_EQUAL((u16)1, block_info_for(a, reused_second).m_slot_index);
                        CHECK_EQUAL((u16)0, block_info_for(a, reused_first).m_slot_index);
                        CHECK_EQUAL((u16)2, region->m_free_slot_index);
                        CHECK_EQUAL((u16)0xffff, region->m_free_list);
                        CHECK_EQUAL((u16)2, region->m_count);
                        CHECK_EQUAL(older->m_o_node, a->m_active_o_region_per_region_index[0]);
                    }
                }
            }
            shutdown(a);
        }

        UNITTEST_TEST(region_and_block_use_separate_arena_regions)
        {
            const alloc_config_t config[] = {{0, 24, 23, 6}};
            allocator_t* a = create_allocator((u64)2 << 24, s_test_capacities, config, 1, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            region_t* region = ntest::create_region(a, 0);
            CHECK_TRUE(region != nullptr);
            if (region != nullptr)
            {
                arena_pool_t& exhausted = a->m_arenas[cArenaTypeBlock];
                const u32 saved = exhausted.m_capacity;
                exhausted.m_capacity = exhausted.m_cursor;
                test_panic_scope_t panic_scope;
#ifndef _NO_EXCEPTIONS
                CHECK_THROW(ntest::create_block(a, region, 0), test_panic_exception_t);
#else
                CHECK_TRUE(ntest::create_block(a, region, 0) == nullptr);
                CHECK_EQUAL((u32)1, panic_scope.m_handler.m_calls);
#endif
                exhausted.m_capacity = saved;
                block_t* block = ntest::create_block(a, region, 0);
                CHECK_TRUE(block != nullptr);
                if (block != nullptr)
                {
                    CHECK_TRUE(&pool_for(a, block) != &pool_for(a, region));
                    CHECK_TRUE(ntest::free_block(a, block));
                }
            }
            shutdown(a);
        }

        UNITTEST_TEST(freeing_block_decommits_only_its_committed_pages)
        {
            const alloc_config_t config[] = {{0, 24, 16, 6}};
            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, config, 1, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            region_t* region = ntest::create_region(a, 0);
            const u32 page_size = v_alloc_get_page_size();
            a->m_bin_config_array[0].m_item_size = page_size;
            block_t* first = region == nullptr ? nullptr : ntest::create_block(a, region, 0);
            a->m_bin_config_array[0].m_item_size = page_size * 2;
            block_t* second = first == nullptr ? nullptr : ntest::create_block(a, region, 0);
            CHECK_TRUE(first != nullptr && second != nullptr);
            if (first != nullptr && second != nullptr)
            {
                byte* first_address = a->m_memory_base;
                byte* second_address = a->m_memory_base + ((u32)1 << 16);
                CHECK_EQUAL((u32)1, first->m_pages);
                CHECK_EQUAL((u32)2, second->m_pages);
                first_address[0] = 0x41;
                second_address[0] = 0x42;
                second_address[page_size * 2 - 1] = 0x43;
                CHECK_TRUE(ntest::free_block(a, second));
                CHECK_EQUAL((u8)0x41, first_address[0]);
                CHECK_EQUAL((u16)1, region->m_count);
                CHECK_EQUAL((u16)1, region->m_free_list);
                CHECK_EQUAL(region->m_o_node, a->m_active_o_region_per_region_index[0]);
                v_alloc_commit(second_address, page_size * 2);
                CHECK_TRUE(ntest::free_block(a, first));
            }
            shutdown(a);
        }

        UNITTEST_TEST(chunk_list_and_metadata_exhaustion)
        {
            const alloc_config_t config[] = {{0, 24, 22, 12}};
            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, config, 1, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            region_t* region = ntest::create_region(a, 0);
            CHECK_TRUE(region != nullptr);
            if (region != nullptr)
            {
                arena_pool_t& exhausted = a->m_arenas[cArenaTypeNode];
                const u32 saved = exhausted.m_capacity;
                exhausted.m_capacity = exhausted.m_cursor;
                test_panic_scope_t panic_scope;
#ifndef _NO_EXCEPTIONS
                CHECK_THROW(ntest::create_chunk(a, region, 0), test_panic_exception_t);
                CHECK_THROW(ntest::create_block(a, region, 0), test_panic_exception_t);
#else
                CHECK_TRUE(ntest::create_chunk(a, region, 0) == nullptr);
                CHECK_EQUAL((u32)1, panic_scope.m_handler.m_calls);
                CHECK_TRUE(ntest::create_block(a, region, 0) == nullptr);
                CHECK_EQUAL((u32)2, panic_scope.m_handler.m_calls);
#endif
                CHECK_EQUAL((u16)0, region->m_count);
                CHECK_EQUAL((u16)0, region->m_free_slot_index);
                CHECK_EQUAL((u32)0, a->m_arenas[cArenaTypeChunk].m_count);
                CHECK_EQUAL((u32)0, a->m_arenas[cArenaTypeBlock].m_count);
                CHECK_EQUAL((u32)1, a->m_arenas[cArenaTypeNode].m_count);
                exhausted.m_capacity = saved;

                chunk_t* first = ntest::create_chunk(a, region, 0);
                CHECK_TRUE(first != nullptr && ntest::allocate_chunk_item(a, first) != nullptr);
                chunk_t* second = ntest::create_chunk(a, region, 0);
                CHECK_TRUE(second != nullptr && ntest::allocate_chunk_item(a, second) != nullptr);
                CHECK_TRUE(first != nullptr && second != nullptr);
                if (first != nullptr && second != nullptr)
                {
                    CHECK_EQUAL(first->m_o_node, node_at(a, second->m_o_node)->m_o_next);
                    CHECK_EQUAL(second->m_o_node, a->m_active_o_chunks_per_bin_index[0]);
                    byte* first_bitmap = ref_at(a, first->m_o_bin1);
                    CHECK_TRUE(first_bitmap == pool_base(a, pool_for(a, first_bitmap)));
                    CHECK_EQUAL((u32)cArenaTypeArray512B, pool_type(a, first_bitmap));
                    CHECK_TRUE(ref_at(a, second->m_o_bin1) == first_bitmap + 512);
                }
            }
            shutdown(a);
        }

        UNITTEST_TEST(active_chunk_list_push_pop)
        {
            const alloc_config_t configs[] = {{0, 24, 14, 1}, {1, 24, 14, 1}};
            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, configs, 2, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            CHECK_TRUE(ntest::pop_active_chunk(a, 0) == nullptr);
            region_t* region = ntest::create_region(a, 0);
            chunk_t* first = region == nullptr ? nullptr : ntest::create_chunk(a, region, 0);
            if (first != nullptr)
                CHECK_TRUE(ntest::allocate_chunk_item(a, first) != nullptr);
            chunk_t* second = first == nullptr ? nullptr : ntest::create_chunk(a, region, 0);
            if (second != nullptr)
                CHECK_TRUE(ntest::allocate_chunk_item(a, second) != nullptr);
            chunk_t* other = second == nullptr ? nullptr : ntest::create_chunk(a, region, 1);
            if (other != nullptr)
                CHECK_TRUE(ntest::allocate_chunk_item(a, other) != nullptr);
            CHECK_TRUE(other != nullptr);
            if (other != nullptr)
            {
                CHECK_EQUAL((u32)0xffffffff, a->m_empty_o_chunks_per_chunk_config_index[a->m_bin_config_array[0].m_chunk_cfg_index]);
                CHECK_TRUE(ntest::pop_active_chunk(a, 0) == second);
                CHECK_TRUE(ntest::pop_active_chunk(a, 1) == other);
                CHECK_TRUE(ntest::pop_active_chunk(a, 1) == nullptr);
                CHECK_TRUE(ntest::pop_active_chunk(a, 0) == first);
                CHECK_TRUE(ntest::pop_active_chunk(a, 0) == nullptr);
                ntest::push_active_chunk(a, first);
                ntest::push_active_chunk(a, second);
                ntest::push_active_chunk(a, other);
                CHECK_TRUE(ntest::pop_active_chunk(a, 0) == second);
                CHECK_TRUE(ntest::pop_active_chunk(a, 0) == first);
                CHECK_TRUE(ntest::pop_active_chunk(a, 0) == nullptr);
                CHECK_TRUE(ntest::pop_active_chunk(a, 1) == other);
                CHECK_TRUE(ntest::pop_active_chunk(a, 1) == nullptr);
                CHECK_EQUAL((u16)3, region->m_count);
            }
            shutdown(a);
        }

        UNITTEST_TEST(cached_chunks_are_indexed_by_configuration)
        {
            const alloc_config_t configs[] = {{0, 24, 14, 1}, {1, 24, 14, 2}};
            allocator_t* a = create_allocator((u64)2 << 24, s_test_capacities, configs, 2, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            region_t* owner = ntest::create_region(a, 0);
            region_t* requester = ntest::create_region(a, 0);
            chunk_t* bin0_chunk = owner == nullptr ? nullptr : ntest::create_chunk(a, owner, 0);
            void* bin0_item = bin0_chunk == nullptr ? nullptr : ntest::allocate_chunk_item(a, bin0_chunk);
            chunk_t* bin1_chunk = owner == nullptr ? nullptr : ntest::create_chunk(a, owner, 1);
            void* bin1_item = bin1_chunk == nullptr ? nullptr : ntest::allocate_chunk_item(a, bin1_chunk);
            chunk_t* live_chunk = owner == nullptr ? nullptr : ntest::create_chunk(a, owner, 0);
            void* live_item = live_chunk == nullptr ? nullptr : ntest::allocate_chunk_item(a, live_chunk);
            CHECK_TRUE(owner != nullptr && requester != nullptr && bin0_chunk != nullptr && bin1_chunk != nullptr && live_chunk != nullptr);
            if (owner != nullptr && requester != nullptr && bin0_chunk != nullptr && bin1_chunk != nullptr && live_chunk != nullptr)
            {
                CHECK_TRUE(bin0_item != nullptr && bin1_item != nullptr);
                CHECK_TRUE(live_item != nullptr);

                ntest::free_chunk_item(a, bin0_chunk, bin0_item);
                ntest::free_chunk_item(a, bin1_chunk, bin1_item);

                const u8 chunk_cfg0 = a->m_bin_config_array[0].m_chunk_cfg_index;
                const u8 chunk_cfg1 = a->m_bin_config_array[1].m_chunk_cfg_index;
                CHECK_TRUE(chunk_cfg0 != chunk_cfg1);
                CHECK_EQUAL(bin0_chunk->m_o_node, a->m_empty_o_chunks_per_chunk_config_index[chunk_cfg0]);
                CHECK_EQUAL(bin1_chunk->m_o_node, a->m_empty_o_chunks_per_chunk_config_index[chunk_cfg1]);
                const u32 chunk_bytes = (u32)1 << 14;
                ntest::maintain(a, chunk_bytes * 3);
                CHECK_EQUAL(bin0_chunk->m_o_node, a->m_cached_o_chunks_per_chunk_config_index[chunk_cfg0]);
                CHECK_EQUAL(bin1_chunk->m_o_node, a->m_cached_o_chunks_per_chunk_config_index[chunk_cfg1]);
                CHECK_EQUAL((u8)cNodeObjectChunk, chunk_info_for(a, bin0_chunk).m_object_kind);
                CHECK_EQUAL((u8)cNodeObjectChunk, chunk_info_for(a, bin1_chunk).m_object_kind);
                CHECK_EQUAL(chunk_cfg0, a->m_bin_config_array[chunk_info_for(a, bin0_chunk).m_bin_index].m_chunk_cfg_index);
                CHECK_EQUAL(chunk_cfg1, a->m_bin_config_array[chunk_info_for(a, bin1_chunk).m_bin_index].m_chunk_cfg_index);

                chunk_t* reused0 = ntest::create_chunk(a, requester, 0);
                chunk_t* reused1 = ntest::create_chunk(a, requester, 1);
                CHECK_TRUE(reused0 == bin0_chunk);
                CHECK_TRUE(reused1 == bin1_chunk);
                CHECK_EQUAL(ref_for(a, owner), reused0->m_o_region);
                CHECK_EQUAL(ref_for(a, owner), reused1->m_o_region);
                CHECK_EQUAL((u32)1, bin_stats_for(a, 0)->m_chunk_cache_reuse_hits_since_maintenance);
                CHECK_EQUAL((u32)1, bin_stats_for(a, 1)->m_chunk_cache_reuse_hits_since_maintenance);
                CHECK_EQUAL((u32)0, chunk_cache_stats_for(a, chunk_cfg0)->m_cached_bytes);
                CHECK_EQUAL((u32)0, chunk_cache_stats_for(a, chunk_cfg1)->m_cached_bytes);
            }
            shutdown(a);
        }

        UNITTEST_TEST(full_region_reuses_empty_and_cached_chunks_and_reactivates)
        {
            const alloc_config_t config[] = {{0, 24, 24, 1}};
            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, config, 1, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            region_t* region = ntest::create_region(a, 0);
            chunk_t* chunk = region == nullptr ? nullptr : ntest::create_chunk(a, region, 0);
            CHECK_TRUE(chunk != nullptr);
            if (chunk != nullptr)
            {
                CHECK_EQUAL(region->m_capacity, region->m_count);
                CHECK_EQUAL((u32)0xffffffff, a->m_active_o_region_per_region_index[0]);
                CHECK_TRUE(ntest::create_chunk(a, region, 0) == chunk);
                void* item = ntest::allocate_chunk_item(a, chunk);
                CHECK_TRUE(item != nullptr);
                if (item != nullptr)
                {
                    const u32 chunk_bytes = (u32)1 << 24;
                    ntest::free_chunk_item(a, chunk, item);
                    ntest::maintain(a, chunk_bytes);
                    CHECK_EQUAL(chunk->m_o_node, a->m_cached_o_chunks_per_chunk_config_index[0]);
                    CHECK_EQUAL(region->m_capacity, region->m_count);
                    CHECK_TRUE(ntest::create_chunk(a, region, 0) == chunk);
                    CHECK_EQUAL((u32)1, bin_stats_for(a, 0)->m_chunk_cache_reuse_hits_since_maintenance);
                    ntest::maintain(a, 0);
                    CHECK_EQUAL((u16)0, region->m_count);
                    CHECK_EQUAL(region->m_o_node, a->m_active_o_region_per_region_index[0]);
                    chunk_t* reused = ntest::create_chunk(a, region, 0);
                    CHECK_TRUE(reused != nullptr);
                    if (reused != nullptr)
                        CHECK_EQUAL((u16)0, chunk_info_for(a, reused).m_slot_index);
                    CHECK_EQUAL(region->m_capacity, region->m_count);
                    CHECK_EQUAL((u32)0xffffffff, a->m_active_o_region_per_region_index[0]);
                }
            }
            shutdown(a);
        }

        UNITTEST_TEST(chunk_creation_prefers_pending_empty_chunks_over_cached_chunks)
        {
            const alloc_config_t config[] = {{0, 24, 14, 2}};
            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, config, 1, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            region_t* owner = ntest::create_region(a, 0);
            region_t* requester = owner;
            chunk_t* cached_candidate = owner == nullptr ? nullptr : ntest::create_chunk(a, owner, 0);
            void* cached_item = cached_candidate == nullptr ? nullptr : ntest::allocate_chunk_item(a, cached_candidate);
            chunk_t* pending_candidate = cached_item == nullptr ? nullptr : ntest::create_chunk(a, owner, 0);
            void* pending_item0 = pending_candidate == nullptr ? nullptr : ntest::allocate_chunk_item(a, pending_candidate);
            CHECK_TRUE(owner != nullptr && requester != nullptr);
            CHECK_TRUE(cached_candidate != nullptr && pending_candidate != nullptr);
            CHECK_TRUE(cached_item != nullptr && pending_item0 != nullptr);
            if (cached_candidate != nullptr && pending_candidate != nullptr && cached_item != nullptr && pending_item0 != nullptr)
            {
                const u32 chunk_bytes = (u32)1 << 14;
                ntest::maintain(a, chunk_bytes * 2);
                ntest::free_chunk_item(a, cached_candidate, cached_item);
                void* pending_item1 = ntest::allocate_chunk_item(a, pending_candidate);
                CHECK_TRUE(pending_item1 != nullptr);
                if (pending_item1 != nullptr)
                {
                    ntest::maintain(a, chunk_bytes * 2);
                    const u8 chunk_config_index = a->m_bin_config_array[0].m_chunk_cfg_index;
                    CHECK_EQUAL(cached_candidate->m_o_node, a->m_cached_o_chunks_per_chunk_config_index[chunk_config_index]);

                    ntest::free_chunk_item(a, pending_candidate, pending_item0);
                    ntest::free_chunk_item(a, pending_candidate, pending_item1);
                    CHECK_EQUAL(pending_candidate->m_o_node, a->m_empty_o_chunks_per_chunk_config_index[chunk_config_index]);
                    CHECK_EQUAL(chunk_bytes, a->m_cached_bytes);
                    CHECK_EQUAL((u32)0, bin_stats_for(a, 0)->m_chunk_cache_reuse_hits_since_maintenance);

                    chunk_t* reused_pending = ntest::create_chunk(a, requester, 0);
                    CHECK_TRUE(reused_pending == pending_candidate);
                    CHECK_EQUAL(cached_candidate->m_o_node, a->m_cached_o_chunks_per_chunk_config_index[chunk_config_index]);
                    CHECK_EQUAL(chunk_bytes, a->m_cached_bytes);
                    CHECK_EQUAL((u32)0, bin_stats_for(a, 0)->m_chunk_cache_reuse_hits_since_maintenance);

                    CHECK_TRUE(ntest::allocate_chunk_item(a, reused_pending) != nullptr);
                    chunk_t* reused_cached = ntest::create_chunk(a, requester, 0);
                    CHECK_TRUE(reused_cached == cached_candidate);
                    CHECK_EQUAL((u32)0, a->m_cached_bytes);
                    CHECK_EQUAL((u32)1, bin_stats_for(a, 0)->m_chunk_cache_reuse_hits_since_maintenance);
                }
            }
            shutdown(a);
        }

        UNITTEST_TEST(cached_blocks_are_indexed_by_bin)
        {
            const alloc_config_t configs[] = {{0, 24, 14, 1}, {1, 24, 14, 1}};
            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, configs, 2, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            region_t* region = ntest::create_region(a, 0);
            block_t* bin0_block = region == nullptr ? nullptr : ntest::create_block(a, region, 0);
            block_t* bin1_block = region == nullptr ? nullptr : ntest::create_block(a, region, 1);
            block_t* live_block = region == nullptr ? nullptr : ntest::create_block(a, region, 0);
            CHECK_TRUE(region != nullptr && bin0_block != nullptr && bin1_block != nullptr && live_block != nullptr);
            if (region != nullptr && bin0_block != nullptr && bin1_block != nullptr && live_block != nullptr)
            {
                const u32 page_size = v_alloc_get_page_size();
                ntest::maintain(a, page_size * 3);
                CHECK_EQUAL((u32)2, bin_stats_for(a, 0)->m_block_allocations_last_maintenance);
                CHECK_EQUAL((u32)1, bin_stats_for(a, 1)->m_block_allocations_last_maintenance);
                CHECK_EQUAL(page_size * 2, block_cache_stats_for(a, 0)->m_cache_budget_bytes);
                CHECK_EQUAL(page_size, block_cache_stats_for(a, 1)->m_cache_budget_bytes);
                CHECK_TRUE(ntest::free_block(a, bin0_block));
                CHECK_TRUE(ntest::free_block(a, bin1_block));
                CHECK_EQUAL(bin0_block->m_o_node, a->m_cached_o_blocks_per_bin_index[0]);
                CHECK_EQUAL(bin1_block->m_o_node, a->m_cached_o_blocks_per_bin_index[1]);
                CHECK_EQUAL((u8)cNodeObjectBlock, block_info_for(a, bin0_block).m_object_kind);
                CHECK_EQUAL((u8)cNodeObjectBlock, block_info_for(a, bin1_block).m_object_kind);
                CHECK_EQUAL((u8)0, block_info_for(a, bin0_block).m_bin_index);
                CHECK_EQUAL((u8)1, block_info_for(a, bin1_block).m_bin_index);

                CHECK_TRUE(ntest::create_block(a, region, 0) == bin0_block);
                CHECK_TRUE(ntest::create_block(a, region, 1) == bin1_block);
                CHECK_EQUAL((u32)1, bin_stats_for(a, 0)->m_block_cache_reuse_hits_since_maintenance);
                CHECK_EQUAL((u32)1, bin_stats_for(a, 1)->m_block_cache_reuse_hits_since_maintenance);
                CHECK_EQUAL((u32)0, block_cache_stats_for(a, 0)->m_cached_bytes);
                CHECK_EQUAL((u32)0, block_cache_stats_for(a, 1)->m_cached_bytes);
            }
            shutdown(a);
        }

        UNITTEST_TEST(allocates_chunk_items_and_reuses_bitmap_entries)
        {
            const alloc_config_t configs[] = {{0, 24, 14, 10}, {1, 24, 14, 10}, {2, 24, 14, 10}, {3, 24, 14, 10}};
            allocator_t* a = create_allocator((u64)2 << 24, s_test_capacities, configs, 4, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            region_t* older = ntest::create_region(a, 0);
            region_t* region = ntest::create_region(a, 0);
            CHECK_TRUE(older != nullptr && region != nullptr);
            if (older != nullptr && region != nullptr)
            {
                chunk_t* first = ntest::create_chunk(a, region, 3);
                CHECK_TRUE(first != nullptr && ntest::allocate_chunk_item(a, first) != nullptr);
                chunk_t* chunk = ntest::create_chunk(a, region, 3);
                CHECK_TRUE(first != nullptr && chunk != nullptr);
                if (first != nullptr && chunk != nullptr)
                {
                    chunk_t* info = chunk;
                    CHECK_EQUAL((u32)24, a->m_bin_config_array[3].m_item_size);
                    CHECK_EQUAL((u32)682, a->m_bin_config_array[3].m_item_capacity);
                    CHECK_EQUAL((u16)24, info->m_item_size);
                    CHECK_EQUAL((u16)682, info->m_item_capacity);
                    byte* expected = a->m_memory_base + ((u64)1 << 24) + ((u64)1 << 14);
                    for (u32 i = 0; i < 67; ++i)
                    {
                        byte* item = (byte*)ntest::allocate_chunk_item(a, chunk);
                        CHECK_TRUE(item == expected + i * 24);
                        if (item != nullptr)
                        {
                            item[0] = (byte)i;
                            item[23] = (byte)(i + 1);
                        }
                    }
                    ntest::free_chunk_item(a, chunk, expected + 64 * 24);
                    CHECK_TRUE(ntest::allocate_chunk_item(a, chunk) == expected + 64 * 24);
                    CHECK_EQUAL((u16)67, info->m_item_free_index);
                    for (u32 i = 67; i < 682; ++i)
                    {
                        byte* item = (byte*)ntest::allocate_chunk_item(a, chunk);
                        CHECK_TRUE(item == expected + i * 24);
                        if (item != nullptr)
                        {
                            item[0] = (byte)i;
                            item[23] = (byte)(i + 1);
                        }
                    }
                    CHECK_EQUAL((u8)1, expected[23]);
                    CHECK_EQUAL((u8)67, expected[66 * 24 + 23]);
                    CHECK_EQUAL((u8)(682 & 0xff), expected[681 * 24 + 23]);
                    CHECK_EQUAL((u16)682, info->m_item_count);
                    CHECK_EQUAL(first->m_o_node, a->m_active_o_chunks_per_bin_index[3]);
                    CHECK_EQUAL((u32)0xffffffff, a->m_empty_o_chunks_per_chunk_config_index[a->m_bin_config_array[3].m_chunk_cfg_index]);
                    ntest::free_chunk_item(a, chunk, expected + 681 * 24);
                    ntest::free_chunk_item(a, chunk, expected + 64 * 24);
                    CHECK_EQUAL((u16)680, info->m_item_count);
                    CHECK_EQUAL((u16)682, info->m_item_free_index);
                    CHECK_EQUAL(chunk->m_o_node, a->m_active_o_chunks_per_bin_index[3]);
                    CHECK_EQUAL(first->m_o_node, node_at(a, chunk->m_o_node)->m_o_next);
                    CHECK_TRUE(ntest::allocate_chunk_item(a, chunk) == expected + 64 * 24);
                    CHECK_TRUE(ntest::allocate_chunk_item(a, chunk) == expected + 681 * 24);
                    CHECK_EQUAL((u16)682, info->m_item_count);
                    CHECK_EQUAL(first->m_o_node, a->m_active_o_chunks_per_bin_index[3]);
                }
            }
            shutdown(a);
        }

        UNITTEST_TEST(allocates_and_reuses_single_level_chunk_items)
        {
            const alloc_config_t config[] = {{0, 24, 14, 1}};
            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, config, 1, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            region_t* region = ntest::create_region(a, 0);
            chunk_t* chunk = region == nullptr ? nullptr : ntest::create_chunk(a, region, 0);
            CHECK_TRUE(chunk != nullptr);
            if (chunk != nullptr)
            {
                chunk_t* info = chunk;
                byte* first = (byte*)ntest::allocate_chunk_item(a, chunk);
                CHECK_TRUE(first == a->m_memory_base);
                byte* second = (byte*)ntest::allocate_chunk_item(a, chunk);
                CHECK_TRUE(second == a->m_memory_base + 8);
                if (first != nullptr && second != nullptr)
                {
                    first[0] = 42;
                    second[7] = 43;
                }
                CHECK_EQUAL((u16)2, info->m_item_count);
                CHECK_EQUAL((u32)0xffffffff, a->m_active_o_chunks_per_bin_index[0]);
                if (first != nullptr && second != nullptr)
                {
                    ntest::free_chunk_item(a, chunk, first);
                    ntest::free_chunk_item(a, chunk, second);
                    CHECK_EQUAL((u32)0xffffffff, a->m_active_o_chunks_per_bin_index[0]);
                    CHECK_EQUAL(chunk->m_o_node, a->m_empty_o_chunks_per_chunk_config_index[0]);
                    CHECK_EQUAL((u16)1, region->m_count);
                    CHECK_EQUAL((u32)0, a->m_cached_bytes);
                    ntest::maintain(a, 0);
                    CHECK_EQUAL((u32)0xffffffff, a->m_empty_o_chunks_per_chunk_config_index[0]);
                    CHECK_EQUAL((u16)0, region->m_count);
                }
            }
            shutdown(a);
        }

        UNITTEST_TEST(freeing_nonfull_chunk_preserves_list_order)
        {
            const alloc_config_t config[] = {{0, 24, 14, 1}};
            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, config, 1, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            region_t* region = ntest::create_region(a, 0);
            chunk_t* first = region == nullptr ? nullptr : ntest::create_chunk(a, region, 0);
            byte* item = first == nullptr ? nullptr : (byte*)ntest::allocate_chunk_item(a, first);
            chunk_t* second = item == nullptr ? nullptr : ntest::create_chunk(a, region, 0);
            CHECK_TRUE(second != nullptr);
            if (second != nullptr)
            {
                ntest::free_chunk_item(a, first, item);
                CHECK_EQUAL((u32)0xffffffff, a->m_active_o_chunks_per_bin_index[0]);
                CHECK_EQUAL(first->m_o_node, a->m_empty_o_chunks_per_chunk_config_index[0]);
                CHECK_EQUAL(second->m_o_node, node_at(a, first->m_o_node)->m_o_next);
                CHECK_EQUAL((u32)0xffffffff, node_at(a, second->m_o_node)->m_o_next);
                CHECK_EQUAL((u16)2, region->m_count);
            }
            shutdown(a);
        }

        UNITTEST_TEST(maintenance_processes_pending_empty_chunks_by_configuration)
        {
            const alloc_config_t configs[] = {{0, 24, 14, 1}, {1, 24, 14, 1}};
            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, configs, 2, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            region_t* region = ntest::create_region(a, 0);
            chunk_t* live = region == nullptr ? nullptr : ntest::create_chunk(a, region, 0);
            void* live_item = live == nullptr ? nullptr : ntest::allocate_chunk_item(a, live);
            chunk_t* pending_empty = region == nullptr ? nullptr : ntest::create_chunk(a, region, 1);
            CHECK_TRUE(live != nullptr && pending_empty != nullptr);
            if (live != nullptr && pending_empty != nullptr)
            {
                const u8 chunk_config_index = a->m_bin_config_array[0].m_chunk_cfg_index;
                CHECK_EQUAL(chunk_config_index, a->m_bin_config_array[1].m_chunk_cfg_index);
                CHECK_TRUE(live_item != nullptr);
                void* pending_item = ntest::allocate_chunk_item(a, pending_empty);
                CHECK_TRUE(pending_item != nullptr);
                if (pending_item != nullptr)
                    ntest::free_chunk_item(a, pending_empty, pending_item);
                CHECK_EQUAL(pending_empty->m_o_node, a->m_empty_o_chunks_per_chunk_config_index[chunk_config_index]);
                CHECK_EQUAL(live->m_o_node, a->m_active_o_chunks_per_bin_index[0]);

                const u32 chunk_bytes = (u32)1 << a->m_chunk_config_array[chunk_config_index].m_chunk_size_shift;
                ntest::maintain(a, chunk_bytes * 2);
                CHECK_EQUAL((u32)0xffffffff, a->m_empty_o_chunks_per_chunk_config_index[chunk_config_index]);
                CHECK_EQUAL(pending_empty->m_o_node, a->m_cached_o_chunks_per_chunk_config_index[chunk_config_index]);
                CHECK_EQUAL(live->m_o_node, a->m_active_o_chunks_per_bin_index[0]);
                CHECK_EQUAL((u16)2, region->m_count);

                chunk_t* reused = ntest::create_chunk(a, region, 1);
                CHECK_TRUE(reused == pending_empty);
                CHECK_EQUAL(reused->m_o_node, a->m_empty_o_chunks_per_chunk_config_index[chunk_config_index]);
                CHECK_TRUE(ntest::allocate_chunk_item(a, reused) != nullptr);
                CHECK_EQUAL(reused->m_o_node, a->m_active_o_chunks_per_bin_index[1]);
            }
            shutdown(a);
        }

        UNITTEST_TEST(maintenance_releases_unallocated_empty_chunks)
        {
            const alloc_config_t config[] = {{0, 24, 14, 1}};
            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, config, 1, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            region_t* region = ntest::create_region(a, 0);
            chunk_t* first = region == nullptr ? nullptr : ntest::create_chunk(a, region, 0);
            CHECK_TRUE(first != nullptr);
            if (first != nullptr)
            {
                CHECK_EQUAL(first->m_o_node, a->m_empty_o_chunks_per_chunk_config_index[0]);
                CHECK_TRUE(ntest::create_chunk(a, region, 0) == first);
                CHECK_EQUAL(first->m_o_node, a->m_empty_o_chunks_per_chunk_config_index[0]);
                CHECK_EQUAL((u32)0, bin_stats_for(a, 0)->m_chunk_cache_reuse_hits_since_maintenance);
                ntest::maintain(a, 0);
                CHECK_EQUAL((u32)0xffffffff, a->m_empty_o_chunks_per_chunk_config_index[0]);
                CHECK_EQUAL((u32)0xffffffff, a->m_active_o_chunks_per_bin_index[0]);
                CHECK_EQUAL((u16)0, region->m_count);
            }
            shutdown(a);
        }

        UNITTEST_TEST(maintenance_distributes_cache_budget_by_bin_activity)
        {
            const alloc_config_t configs[] = {{0, 24, 14, 1}, {1, 24, 14, 1}, {2, 24, 15, 1}};
            allocator_t* a = create_allocator((u64)2 << 24, s_test_capacities, configs, 3, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            region_t* small_region = ntest::create_region(a, a->m_bin_config_array[0].m_region_cfg_index);
            region_t* large_region = ntest::create_region(a, a->m_bin_config_array[2].m_region_cfg_index);
            chunk_t* bin0_chunk = small_region == nullptr ? nullptr : ntest::create_chunk(a, small_region, 0);
            if (bin0_chunk != nullptr)
            {
                CHECK_TRUE(ntest::allocate_chunk_item(a, bin0_chunk) != nullptr);
                CHECK_TRUE(ntest::allocate_chunk_item(a, bin0_chunk) != nullptr);
            }
            chunk_t* bin1_chunk = small_region == nullptr ? nullptr : ntest::create_chunk(a, small_region, 1);
            if (bin1_chunk != nullptr)
                CHECK_TRUE(ntest::allocate_chunk_item(a, bin1_chunk) != nullptr);
            chunk_t* bin2_chunk = large_region == nullptr ? nullptr : ntest::create_chunk(a, large_region, 2);
            if (bin2_chunk != nullptr)
                CHECK_TRUE(ntest::allocate_chunk_item(a, bin2_chunk) != nullptr);
            CHECK_TRUE(bin0_chunk != nullptr && bin1_chunk != nullptr && bin2_chunk != nullptr);
            if (bin0_chunk != nullptr && bin1_chunk != nullptr && bin2_chunk != nullptr)
            {
                const u32 budget = (u32)1 << 20;
                ntest::maintain(a, budget);
                const u8 shared_chunk_config = a->m_bin_config_array[0].m_chunk_cfg_index;
                const u8 separate_chunk_config = a->m_bin_config_array[2].m_chunk_cfg_index;
                CHECK_EQUAL(shared_chunk_config, a->m_bin_config_array[1].m_chunk_cfg_index);
                CHECK_EQUAL((u32)2, bin_stats_for(a, 0)->m_chunk_allocations_last_maintenance);
                CHECK_EQUAL((u32)1, bin_stats_for(a, 1)->m_chunk_allocations_last_maintenance);
                CHECK_EQUAL((u32)1, bin_stats_for(a, 2)->m_chunk_allocations_last_maintenance);
                CHECK_EQUAL((u64)3, a->m_chunk_activity_per_chunk_config[shared_chunk_config]);
                CHECK_EQUAL((u64)1, a->m_chunk_activity_per_chunk_config[separate_chunk_config]);
                CHECK_EQUAL(budget * 3 / 4, chunk_cache_stats_for(a, shared_chunk_config)->m_cache_budget_bytes);
                CHECK_EQUAL(budget / 4, chunk_cache_stats_for(a, separate_chunk_config)->m_cache_budget_bytes);
                CHECK_EQUAL((u32)0, bin_stats_for(a, 0)->m_chunk_allocations_since_maintenance);
                CHECK_EQUAL((u32)0, bin_stats_for(a, 1)->m_chunk_allocations_since_maintenance);
                CHECK_EQUAL((u32)0, bin_stats_for(a, 2)->m_chunk_allocations_since_maintenance);
            }
            shutdown(a);
        }

        UNITTEST_TEST(cache_retention_is_independent_of_owner_region_activity)
        {
            const alloc_config_t config[] = {{0, 24, 14, 2}};
            allocator_t* a = create_allocator((u64)2 << 24, s_test_capacities, config, 1, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            region_t* owner = ntest::create_region(a, 0);
            region_t* active = ntest::create_region(a, 0);
            chunk_t* cached_chunk = owner == nullptr ? nullptr : ntest::create_chunk(a, owner, 0);
            void* owner_item = cached_chunk == nullptr ? nullptr : ntest::allocate_chunk_item(a, cached_chunk);
            chunk_t* active_chunk = active == nullptr ? nullptr : ntest::create_chunk(a, active, 0);
            void* active_item = active_chunk == nullptr ? nullptr : ntest::allocate_chunk_item(a, active_chunk);
            CHECK_TRUE(cached_chunk != nullptr && active_chunk != nullptr);
            if (cached_chunk != nullptr && active_chunk != nullptr)
            {
                CHECK_TRUE(owner_item != nullptr);
                CHECK_TRUE(active_item != nullptr);
                ntest::maintain(a, (u32)1 << 16);
                ntest::free_chunk_item(a, cached_chunk, owner_item);
                CHECK_EQUAL(cached_chunk->m_o_node, a->m_empty_o_chunks_per_chunk_config_index[0]);
                CHECK_EQUAL((u32)0, chunk_cache_stats_for(a, 0)->m_cached_bytes);
                CHECK_TRUE(ntest::allocate_chunk_item(a, active_chunk) != nullptr);
                ntest::maintain(a, (u32)1 << 16);
                CHECK_EQUAL(cached_chunk->m_o_node, a->m_cached_o_chunks_per_chunk_config_index[0]);
                CHECK_EQUAL((u32)1 << 14, chunk_cache_stats_for(a, 0)->m_cached_bytes);

                CHECK_TRUE(ntest::allocate_chunk_item(a, active_chunk) != nullptr);
                ntest::maintain(a, (u32)1 << 16);
                CHECK_EQUAL(cached_chunk->m_o_node, a->m_cached_o_chunks_per_chunk_config_index[0]);
                CHECK_EQUAL((u32)1 << 14, chunk_cache_stats_for(a, 0)->m_cached_bytes);
                CHECK_EQUAL((u16)1, owner->m_count);
            }
            shutdown(a);
        }

        UNITTEST_TEST(maintenance_prunes_cached_blocks_to_global_budget)
        {
            const alloc_config_t config[] = {{0, 24, 16, 6}};
            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, config, 1, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            region_t* region = ntest::create_region(a, 0);
            block_t* first = region == nullptr ? nullptr : ntest::create_block(a, region, 0);
            block_t* second = first == nullptr ? nullptr : ntest::create_block(a, region, 0);
            CHECK_TRUE(first != nullptr && second != nullptr);
            if (first != nullptr && second != nullptr)
            {
                const u32 page_size = v_alloc_get_page_size();
                ntest::maintain(a, page_size * 2);
                CHECK_EQUAL((u32)2, bin_stats_for(a, 0)->m_block_allocations_last_maintenance);
                CHECK_EQUAL(page_size * 2, block_cache_stats_for(a, 0)->m_cache_budget_bytes);
                CHECK_TRUE(ntest::free_block(a, first));
                CHECK_EQUAL(page_size, block_cache_stats_for(a, 0)->m_cached_bytes);
                CHECK_EQUAL((u16)2, region->m_count);

                block_t* reused = ntest::create_block(a, region, 0);
                CHECK_TRUE(reused == first);
                CHECK_EQUAL((u32)1, bin_stats_for(a, 0)->m_block_cache_reuse_hits_since_maintenance);
                CHECK_TRUE(ntest::free_block(a, reused));
                CHECK_EQUAL(page_size, block_cache_stats_for(a, 0)->m_cached_bytes);
                ntest::maintain(a, 0);
                CHECK_EQUAL((u32)0, block_cache_stats_for(a, 0)->m_cached_bytes);
                CHECK_EQUAL((u32)0, a->m_cached_bytes);
                CHECK_EQUAL((u16)1, region->m_count);
                CHECK_TRUE(ntest::free_block(a, second));
                CHECK_EQUAL((u16)0, region->m_count);
            }
            shutdown(a);
        }

        UNITTEST_TEST(chunk_creation_commits_every_page_before_item_allocation)
        {
            const alloc_config_t config[] = {{0, 24, 16, 1}};
            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, config, 1, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            region_t* region = ntest::create_region(a, 0);
            chunk_t* first = region == nullptr ? nullptr : ntest::create_chunk(a, region, 0);
            CHECK_TRUE(first != nullptr);
            if (first != nullptr)
            {
                CHECK_TRUE(ntest::allocate_chunk_item(a, first) != nullptr);
                const u32 chunk_size = (u32)1 << 16;
                a->m_memory_base[chunk_size - 1] = 0xa5;
                u32* slots = (u32*)(ref_at(a, region->m_o_array));
                region->m_free_slot_index = 2;
                region->m_free_list = 1;
                slots[1] = 0xffffu;
                chunk_t* chunk = ntest::create_chunk(a, region, 0);
                CHECK_TRUE(chunk != nullptr);
                if (chunk != nullptr)
                {
                    CHECK_EQUAL((u16)1, chunk_info_for(a, chunk).m_slot_index);
                    CHECK_EQUAL((u16)2, region->m_free_slot_index);
                    byte* memory = a->m_memory_base + chunk_size;
                    const u32 page_size = v_alloc_get_page_size();
                    for (u32 i = 0; i < chunk_size; i += page_size)
                        memory[i] = (byte)(i / page_size + 1);
                    memory[chunk_size - 1] = 0x5a;
                    CHECK_EQUAL((u8)0xa5, a->m_memory_base[chunk_size - 1]);
                    CHECK_EQUAL((u8)0x5a, memory[chunk_size - 1]);
                    CHECK_TRUE(ntest::allocate_chunk_item(a, chunk) == memory);
                    CHECK_EQUAL((u8)1, memory[0]);
                }
            }
            shutdown(a);
        }

        UNITTEST_TEST(chunk_item_stride_preserves_alignment)
        {
            const alloc_config_t configs[] = {{0, 24, 14, 12}, {1, 24, 14, 12}};
            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, configs, 2, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            region_t* region = ntest::create_region(a, 0);
            chunk_t* chunk = region == nullptr ? nullptr : ntest::create_chunk(a, region, 1);
            CHECK_TRUE(chunk != nullptr);
            if (chunk != nullptr)
            {
                CHECK_EQUAL((u32)16, a->m_bin_config_array[1].m_item_size);
                CHECK_EQUAL((u32)1024, a->m_bin_config_array[1].m_item_capacity);
                CHECK_TRUE(ntest::allocate_chunk_item(a, chunk) == a->m_memory_base);
                CHECK_TRUE(ntest::allocate_chunk_item(a, chunk) == a->m_memory_base + 16);
            }
            shutdown(a);
        }

        UNITTEST_TEST(per_type_arena_capacity_commit_and_reuse)
        {
            u32 capacities[cArenaTypeCount];
            for (u32 i = 0; i < cArenaTypeCount; ++i)
                capacities[i] = 1;
            capacities[cArenaTypeArray16384B] = 5;
            capacities[cArenaTypeArray8B] = 3;
            allocator_t* a = create_allocator((u64)1 << 24, capacities, s_test_configs, DARRAYSIZE(s_test_configs), 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            arena_pool_t& pool = a->m_arenas[cArenaTypeArray16384B];
            const u32 page_size = v_alloc_get_page_size();
            byte* items[5] = {};
            for (u32 i = 0; i < DARRAYSIZE(items); ++i)
            {
                items[i] = (byte*)ntest::arena_pool_allocate(a, cArenaTypeArray16384B);
                CHECK_TRUE(items[i] == pool.m_base + (u64)i * 16384);
                CHECK_EQUAL((u32)(((u64)(i + 1) * 16384 + page_size - 1) / page_size), pool.m_committed_pages);
                if (items[i] != nullptr)
                {
                    items[i][0] = (byte)i;
                    items[i][16383] = (byte)i;
                }
            }
            CHECK_NULL(ntest::arena_pool_allocate(a, cArenaTypeArray16384B));
            void* small[3];
            for (u32 i = 0; i < DARRAYSIZE(small); ++i)
                small[i] = ntest::arena_pool_allocate(a, cArenaTypeArray8B);
            CHECK_TRUE(small[0] != nullptr && small[1] != nullptr && small[2] != nullptr);
            CHECK_NULL(ntest::arena_pool_allocate(a, cArenaTypeArray8B));
            CHECK_EQUAL((u32)1, a->m_arenas[cArenaTypeArray8B].m_committed_pages);
            void* block = ntest::arena_pool_allocate(a, cArenaTypeBlock);
            CHECK_TRUE(block != nullptr);
            CHECK_NULL(ntest::arena_pool_allocate(a, cArenaTypeBlock));
            const u32 committed = pool.m_committed_pages;
            ntest::arena_pool_free(a, cArenaTypeArray16384B, items[1]);
            CHECK_TRUE(ntest::arena_pool_allocate(a, cArenaTypeArray16384B) == items[1]);
            CHECK_NULL(ntest::arena_pool_allocate(a, cArenaTypeArray16384B));
            for (u32 i = 0; i < DARRAYSIZE(items); ++i)
                ntest::arena_pool_free(a, cArenaTypeArray16384B, items[i]);
            CHECK_EQUAL((u32)0, pool.m_count);
            CHECK_EQUAL(committed, pool.m_committed_pages);
            CHECK_TRUE(ntest::arena_pool_allocate(a, cArenaTypeArray16384B) == items[4]);
            CHECK_EQUAL((u32)1, a->m_arenas[cArenaTypeBlock].m_count);
            shutdown(a);
        }

        UNITTEST_TEST(arena_indices_exceed_16_bits)
        {
            u32 capacities[cArenaTypeCount];
            for (u32 i = 0; i < cArenaTypeCount; ++i)
                capacities[i] = 1;
            const u32 count = 65537;
            capacities[cArenaTypeArray8B] = count;
            allocator_t* a = create_allocator((u64)1 << 24, capacities, s_test_configs, DARRAYSIZE(s_test_configs), 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            void* item = nullptr;
            for (u32 i = 0; i < count; ++i)
            {
                item = ntest::arena_pool_allocate(a, cArenaTypeArray8B);
                if (item == nullptr)
                    break;
            }
            CHECK_TRUE(item != nullptr);
            if (item == nullptr)
            {
                shutdown(a);
                return;
            }
            arena_pool_t& pool = a->m_arenas[cArenaTypeArray8B];
            CHECK_TRUE(item == pool.m_base + (u64)(count - 1) * 8);
            CHECK_EQUAL(count, pool.m_count);
            CHECK_EQUAL(count, pool.m_cursor);
            CHECK_EQUAL(((u32)cArenaTypeArray8B << 24) | (count - 1), ref_for(a, item));
            CHECK_TRUE(ref_at(a, ref_for(a, item)) == item);
            CHECK_NULL(ntest::arena_pool_allocate(a, cArenaTypeArray8B));
            ntest::arena_pool_free(a, cArenaTypeArray8B, item);
            CHECK_TRUE(ntest::arena_pool_allocate(a, cArenaTypeArray8B) == item);
            shutdown(a);
        }
        UNITTEST_TEST(tags_chunk_items_independently_and_resets_on_reuse)
        {
            allocator_t* a = initialize_test((u64)1 << 24, 8192);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            byte* first = (byte*)allocate(a, 8);
            byte* second = (byte*)allocate(a, 8);
            CHECK_TRUE(first != nullptr && second != nullptr);
            if (first != nullptr && second != nullptr)
            {
                u32 tag = 0xffffffffu;
                CHECK_TRUE(get_tag(a, first, tag));
                CHECK_EQUAL((u32)0, tag);
                CHECK_TRUE(get_tag(a, second, tag));
                CHECK_EQUAL((u32)0, tag);
                CHECK_TRUE(set_tag(a, first + 1, 0x12345678));
                CHECK_TRUE(set_tag(a, second, 0xabcdef01));
                CHECK_TRUE(get_tag(a, first, tag));
                CHECK_EQUAL((u32)0x12345678, tag);
                CHECK_TRUE(get_tag(a, second + 7, tag));
                CHECK_EQUAL((u32)0xabcdef01, tag);
                CHECK_TRUE(set_tag(a, first, 0));
                CHECK_TRUE(get_tag(a, first, tag));
                CHECK_EQUAL((u32)0, tag);
                CHECK_TRUE(set_tag(a, first, 42));
                byte* original_first = first;
                deallocate(a, first);
                first = (byte*)allocate(a, 8);
                CHECK_TRUE(first == original_first);
                if (first != nullptr)
                {
                    CHECK_TRUE(get_tag(a, first, tag));
                    CHECK_EQUAL((u32)0, tag);
                    CHECK_TRUE(get_tag(a, second, tag));
                    CHECK_EQUAL((u32)0xabcdef01, tag);
                    CHECK_TRUE(set_tag(a, first, 73));
                }
                deallocate(a, first);
                deallocate(a, second);
                maintain(a, 1u << 14);
                CHECK_EQUAL((u32)1 << 14, a->m_cached_bytes);
                first = (byte*)allocate(a, 8);
                CHECK_TRUE(first == original_first);
                if (first != nullptr)
                {
                    CHECK_TRUE(get_tag(a, first, tag));
                    CHECK_EQUAL((u32)0, tag);
                    deallocate(a, first);
                }
            }
            else
            {
                deallocate(a, first);
                deallocate(a, second);
            }
            shutdown(a);
        }

        UNITTEST_TEST(tags_reset_when_chunk_changes_bins)
        {
            const alloc_config_t configs[] = {{0, 24, 14, 7}, {1, 24, 14, 7}, {2, 24, 14, 7}};
            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, configs, DARRAYSIZE(configs), 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            byte* first = (byte*)allocate(a, 8);
            CHECK_TRUE(first != nullptr);
            if (first != nullptr)
            {
                CHECK_TRUE(set_tag(a, first, 123));
                deallocate(a, first);
                byte* reused = (byte*)allocate(a, 16);
                CHECK_TRUE(reused == first);
                if (reused != nullptr)
                {
                    u32 tag = 0xffffffffu;
                    CHECK_TRUE(get_tag(a, reused, tag));
                    CHECK_EQUAL((u32)0, tag);
                    CHECK_TRUE(set_tag(a, reused + 15, 456));
                    CHECK_TRUE(get_tag(a, reused, tag));
                    CHECK_EQUAL((u32)456, tag);
                    deallocate(a, reused);
                }
            }
            shutdown(a);
        }

        UNITTEST_TEST(tags_chunk_items_at_maximum_capacity)
        {
            for (u8 shift = 11; shift <= 12; ++shift)
            {
                const alloc_config_t config[] = {{0, 24, 15, shift}};
                allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, config, 1, 8, 8, 2);
                CHECK_TRUE(a != nullptr);
                if (a == nullptr)
                    continue;

                const u32 capacity = (u32)1 << shift;
                byte* items[4096] = {};
                u32 count = 0;
                for (; count < capacity; ++count)
                {
                    items[count] = (byte*)allocate(a, 8);
                    CHECK_TRUE(items[count] != nullptr);
                    if (items[count] == nullptr)
                        break;
                }
                if (count == capacity)
                {
                    chunk_t* chunk = nullptr;
                    block_t* block = nullptr;
                    CHECK_TRUE(ntest::get_chunk_or_block_from_pointer(a, items[0], chunk, block));
                    CHECK_TRUE(chunk != nullptr && block == nullptr);
                    if (chunk != nullptr)
                        CHECK_EQUAL((u32)(shift == 12 ? cArenaTypeArray16384B : cArenaTypeArray8192B), chunk->m_o_tags >> 24);
                    const u32 indices[] = {0, 1023, capacity - 1};
                    for (u32 i = 0; i < DARRAYSIZE(indices); ++i)
                    {
                        u32 tag = 99;
                        CHECK_TRUE(get_tag(a, items[indices[i]], tag));
                        CHECK_EQUAL((u32)0, tag);
                        CHECK_TRUE(set_tag(a, items[indices[i]], indices[i] + 1));
                    }
                    if (capacity > 2048)
                    {
                        CHECK_TRUE(set_tag(a, items[2047], 2048));
                        CHECK_TRUE(set_tag(a, items[2048], 2049));
                    }
                    for (u32 i = 0; i < DARRAYSIZE(indices); ++i)
                    {
                        u32 tag = 0;
                        CHECK_TRUE(get_tag(a, items[indices[i]], tag));
                        CHECK_EQUAL(indices[i] + 1, tag);
                    }
                    if (capacity > 2048)
                    {
                        u32 tag = 0;
                        CHECK_TRUE(get_tag(a, items[2047], tag));
                        CHECK_EQUAL((u32)2048, tag);
                        CHECK_TRUE(get_tag(a, items[2048], tag));
                        CHECK_EQUAL((u32)2049, tag);
                    }
                }
                for (u32 i = 0; i < count; ++i)
                    deallocate(a, items[i]);
                maintain(a, 0);
                CHECK_EQUAL((u32)0, a->m_arenas[shift == 12 ? cArenaTypeArray16384B : cArenaTypeArray8192B].m_count);
                shutdown(a);
            }
        }

        UNITTEST_TEST(tags_blocks_and_rejects_invalid_pointers)
        {
            const alloc_config_t configs[] = {{0, 24, 23, 0}};
            allocator_t* a = create_allocator((u64)2 << 24, s_test_capacities, configs, DARRAYSIZE(configs), 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            const u32 sentinel = 0x12345678;
            u32 tag = sentinel;
            CHECK_FALSE(set_tag(nullptr, a->m_memory_base, 1));
            CHECK_FALSE(get_tag(nullptr, a->m_memory_base, tag));
            CHECK_EQUAL(sentinel, tag);
            CHECK_FALSE(set_tag(a, nullptr, 1));
            CHECK_FALSE(get_tag(a, nullptr, tag));
            CHECK_EQUAL(sentinel, tag);
            CHECK_FALSE(set_tag(a, &tag, 1));
            CHECK_FALSE(get_tag(a, &tag, tag));
            CHECK_EQUAL(sentinel, tag);
            CHECK_FALSE(set_tag(a, a->m_memory_base, 1));
            CHECK_FALSE(get_tag(a, a->m_memory_base, tag));
            CHECK_EQUAL(sentinel, tag);
            CHECK_FALSE(set_tag(a, a->m_memory_base + ((u64)1 << 24), 1));
            CHECK_FALSE(get_tag(a, a->m_memory_base + ((u64)1 << 24), tag));
            CHECK_EQUAL(sentinel, tag);

            byte* first = (byte*)allocate(a, 8);
            byte* second = (byte*)allocate(a, 8);
            CHECK_TRUE(first != nullptr && second != nullptr);
            if (first != nullptr && second != nullptr)
            {
                const u32 page_size = v_alloc_get_page_size();
                CHECK_TRUE(get_tag(a, first, tag));
                CHECK_EQUAL((u32)0, tag);
                CHECK_TRUE(set_tag(a, first + page_size - 1, 17));
                CHECK_TRUE(set_tag(a, second, 29));
                CHECK_TRUE(get_tag(a, first, tag));
                CHECK_EQUAL((u32)17, tag);
                CHECK_TRUE(get_tag(a, second, tag));
                CHECK_EQUAL((u32)29, tag);
                tag = sentinel;
                CHECK_FALSE(set_tag(a, first + page_size, 1));
                CHECK_FALSE(get_tag(a, first + page_size, tag));
                CHECK_EQUAL(sentinel, tag);

                maintain(a, page_size * 2);
                deallocate(a, first);
                first = (byte*)allocate(a, 8);
                CHECK_TRUE(first != nullptr);
                if (first != nullptr)
                {
                    CHECK_TRUE(get_tag(a, first, tag));
                    CHECK_EQUAL((u32)0, tag);
                    CHECK_TRUE(get_tag(a, second, tag));
                    CHECK_EQUAL((u32)29, tag);
                }
            }
            deallocate(a, first);
            deallocate(a, second);
            shutdown(a);
        }

        UNITTEST_TEST(tags_reject_chunk_padding)
        {
            allocator_t* a = initialize_test((u64)1 << 24, 8192);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;
            byte* item = (byte*)allocate(a, 17);
            CHECK_TRUE(item != nullptr);
            if (item != nullptr)
            {
                u32 tag = 0x12345678;
                byte* padding = item + 682 * 24;
                CHECK_FALSE(set_tag(a, padding, 1));
                CHECK_FALSE(get_tag(a, padding, tag));
                CHECK_EQUAL((u32)0x12345678, tag);
                deallocate(a, item);
            }
            shutdown(a);
        }

        UNITTEST_TEST(get_size_reports_chunk_item_sizes)
        {
            allocator_t* a = initialize_test((u64)1 << 24, 8192);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            byte* first = (byte*)allocate(a, 8);
            byte* rounded = (byte*)allocate(a, 17);
            CHECK_TRUE(first != nullptr && rounded != nullptr);
            if (first != nullptr && rounded != nullptr)
            {
                u32 size = 0;
                CHECK_TRUE(get_size(a, first, size));
                CHECK_EQUAL((u32)8, size);
                CHECK_TRUE(get_size(a, rounded, size));
                CHECK_EQUAL((u32)24, size);
                size = 0;
                CHECK_TRUE(get_size(a, rounded + 1, size));
                CHECK_EQUAL((u32)24, size);
            }
            deallocate(a, first);
            deallocate(a, rounded);
            shutdown(a);
        }

        UNITTEST_TEST(get_size_reports_block_pages_and_rejects_invalid_pointers)
        {
            const alloc_config_t configs[] = {{0, 24, 23, 0}};
            allocator_t* a = create_allocator((u64)2 << 24, s_test_capacities, configs, DARRAYSIZE(configs), 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            const u32 sentinel = 0x12345678;
            u32 size = sentinel;
            CHECK_FALSE(get_size(nullptr, a->m_memory_base, size));
            CHECK_EQUAL(sentinel, size);
            CHECK_FALSE(get_size(a, nullptr, size));
            CHECK_EQUAL(sentinel, size);
            CHECK_FALSE(get_size(a, &size, size));
            CHECK_EQUAL(sentinel, size);
            CHECK_FALSE(get_size(a, a->m_memory_base, size));
            CHECK_EQUAL(sentinel, size);
            CHECK_FALSE(get_size(a, a->m_memory_base + ((u64)1 << 24), size));
            CHECK_EQUAL(sentinel, size);

            byte* block = (byte*)allocate(a, 8);
            CHECK_TRUE(block != nullptr);
            if (block != nullptr)
            {
                const u32 page_size = v_alloc_get_page_size();
                CHECK_TRUE(get_size(a, block, size));
                CHECK_EQUAL(page_size, size);
                size = 0;
                CHECK_TRUE(get_size(a, block + page_size - 1, size));
                CHECK_EQUAL(page_size, size);

                size = sentinel;
                CHECK_FALSE(get_size(a, block + page_size, size));
                CHECK_EQUAL(sentinel, size);
                CHECK_FALSE(get_size(a, a->m_memory_base + ((u64)1 << 23), size));
                CHECK_EQUAL(sentinel, size);
                deallocate(a, block);
            }
            shutdown(a);
        }

        UNITTEST_TEST(allocates_and_deallocates_chunk_items)
        {
            allocator_t* a = initialize_test((u64)1 << 24, 8192);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            CHECK_TRUE(allocate(nullptr, 8) == nullptr);
            CHECK_TRUE(allocate(a, 0) == nullptr);
            byte* first = (byte*)allocate(a, 8);
            byte* second = (byte*)allocate(a, 8);
            CHECK_TRUE(first == a->m_memory_base);
            if (first != nullptr && second != nullptr)
            {
                CHECK_TRUE(second == first + 8);
                deallocate(a, nullptr);
                deallocate(a, first);
                CHECK_TRUE(allocate(a, 8) == first);
                deallocate(a, second);
                deallocate(a, first);
            }
            shutdown(a);
        }

        UNITTEST_TEST(allocates_and_deallocates_block_items)
        {
            const u32 block_bin_index = 26;
            alloc_config_t configs[block_bin_index + 1];
            for (u32 i = 0; i <= block_bin_index; ++i)
                configs[i] = {block_bin_index, 24, 23, 0};

            allocator_t* a = create_allocator((u64)1 << 24, s_test_capacities, configs, block_bin_index + 1, 8, 8, 2);
            CHECK_TRUE(a != nullptr);
            if (a == nullptr)
                return;

            void* item = allocate(a, 65536);
            CHECK_TRUE(item == a->m_memory_base);
            chunk_t* chunk = nullptr;
            block_t* block = nullptr;
            CHECK_TRUE(ntest::get_chunk_or_block_from_pointer(a, item, chunk, block));
            CHECK_TRUE(chunk == nullptr && block != nullptr);
            if (block != nullptr)
            {
                deallocate(a, item);
                void* reused = allocate(a, 65536);
                CHECK_TRUE(reused == item);
                deallocate(a, reused);
            }
            shutdown(a);
        }

    }
}
UNITTEST_SUITE_END
