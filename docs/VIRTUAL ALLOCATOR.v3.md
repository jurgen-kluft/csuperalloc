# Virtual Allocator v3.0

Goal: more simplified logic.

The v3 allocator is under development and is separate from the existing public allocator.
Its initialization accepts a managed virtual-address range (a multiple of 16 MiB), an arena reservation size and an arena-region size. The arena-region size must be a power of two, at least 8192 bytes and one system page, and large enough for each metadata structure. The arena reservation must be a nonzero multiple of the arena-region size, fit within 32-bit offsets and contain fewer than 16384 arena regions. For example, a 1 GiB reservation divided into 4 MiB arena regions has 256 descriptors.

The arena regions are shared by fourteen allocation classes: one each for chunks, regions and blocks, and eleven for arrays of 8 through 8192 bytes. A class obtains an unused arena region when it needs space; full regions leave its available list and return when an item is freed. Once its last item is freed, an arena region can be assigned to any class. Its committed pages remain committed until shutdown and are reused on reassignment. Each 32-byte descriptor stores its pool index and a cursor offset; its base address is derived from the arena base. The descriptor for a live metadata offset is found from its offset relative to the arena base; the descriptor records its current class. These arena regions are distinct from managed `region_t` regions.

Initialization uses `v_alloc_*` directly; physical pages for arena regions are committed as needed. `create_allocator` returns an allocator owned by its configuration reservation. Call `shutdown` when finished; on success the pointer is invalid. If shutdown fails, retry it with the same pointer. Top-level allocation and deallocation remain unfinished.

Initialization also takes a caller-owned array of `alloc_config_t` entries and its count. Entries must have consecutive allocation-size indices starting at zero; the input is used only during initialization. D must be 2 or 4, and the minimum allocation size and alignment must currently both be 8 bytes. The table may cover fewer size classes, but its final class must not exceed 2 GiB. Allocation sizes are aligned to 8 bytes before selecting a class.

The failing legacy allocator stress test is disabled by default; define `D_ENABLE_LEGACY_SUPERALLOC_STRESS_TEST` to run it.

Configuration storage reserves generous fixed space plus the arena descriptors and region lookup table. Initialization commits the allocator first, then commits additional pages as the configuration cursor advances. Unused reserved pages remain uncommitted. After the allocator object it contains 256 two-byte chunk slots, 256 two-byte region slots, 256 eight-byte bin slots and the arena descriptors. During initialization, a 32 by 32 byte presence table follows these arrays and is reused for each configuration pass; its space is then reused for the remaining metadata. Each bin stores indices into the deduplicated chunk and region arrays, its aligned item size as a 32-bit value and its usable capacity as a 16-bit value.

Regions remain mapped for the allocator lifetime. Empty chunks and blocks use region-local cache lists while their committed managed-memory bytes fit the allowance assigned by the most recent maintenance pass. Objects over budget are decommitted and their slots and metadata are released. Metadata arena storage is recycled through its arena pools.

Note: Actually we can re-use the meta-data of chunk_t and block_t since a region has an array of indices to the chunks/blocks it contains.

- A region has a fixed size, for example 16 MB
- A chunked region is for small allocations
- A block-based region is for larger allocations

- A space can hold N regions
- A region can hold N chunks/blocks

Allocation sizes are computed based on a divisor (D is 2, 4 or 8), and an allocation range is defined as (1 << N, 1 << (N+1)). There are thus D number of sizes in an allocation range.

Example: If D is 4, then an allocation range (64, 128) will have 4 allocation sizes: 64, 80, 96, 112.
A chunk is allocated for an allocation range, this means that the maximum number of allocations it can hold is determined by the size of the chunk and the smallest allocation size within that range, (chunk-size / (1 << N)). So the bitvec data should have enough bits to track all possible allocations within the chunk.

The allocator will have an array of list heads for different allocation ranges. Whenever a chunk has free elements, it will be added to the appropriate free-list based on its allocation range. When a chunk becomes completely full, it will be removed from the free-list.

The allocator also has an array of list heads to hold regions of particular sizes that still have unused chunks or blocks. This allows the allocator to quickly find regions with available ununsed chunks/blocks.

To allocate a new region, the allocator simply uses the address space and advances the pointer by the necessary size of the region, e.g. 16 MB, 32, 64, 128, 256 MB, etc.. 
A region size is a multiple of 16 MB, e.g. 16 MB << N, and it needs to fill (1 << N) items in the region array pointing to the same region, this is to make sure that a deallocation can find the correct region entry in the array.

Region creation advances in 16 MiB units relative to the managed base, allocates the region's slot array and adds it to its configuration's active list. The array is not initialized; `m_free_slot_index` marks the first never-used slot. Allocator creation validates region sizes, page-sized or larger slots and the 2048-slot limit, and requires each aligned item size to fit its configured slot; region creation assumes these configuration invariants. Allocation failures do not consume address space. The slot-pop helper returns -1 when neither a recycled nor a virgin slot is available. Active-region list push and pop use LIFO order per region configuration; pop returns null when the list is empty.

Chunk and block creation use a virgin slot or a recycled slot from the active region. Chunk creation assumes that region has an available slot. A full region is removed from the active-list head. Chunk metadata is added to the bin's not-full list; its free bitmap is initialized lazily, with secondary storage only above 64 items. Item capacity is limited to 4096.
The item stride and usable item capacity are computed for each bin at allocator creation, capped by both the bitmap capacity and the space in a chunk. Chunk metadata occupies one arena slot and stores the bitmap, count, 16-bit item stride and capacity. Chunk items must be at most 65535 bytes; larger items must use blocks. Chunk and array slots are 8-byte aligned; region and block slots are 4-byte aligned. Any arena-region tail shorter than a slot remains unused.
Chunk creation commits the entire chunk before publishing it; failure leaves the region and lists unchanged. Block creation commits the page-rounded bin size before publishing it and rolls back its metadata and slot if commitment fails. Allocation reuses freed bitmap entries before virgin indices and removes a full chunk from the not-full-list head. Freeing an item returns it to the bitmap and puts a previously full chunk back on the not-full list. When a chunk or block becomes empty, it is retained on its owning region's cache list only if that region's current allowance and the allocator's global cache-byte budget permit it; otherwise its committed pages and metadata are released. Cache reuse is region-local and requires a matching chunk configuration or block bin.

`maintain(allocator, cached_byte_budget)` updates region allowances in proportion to the number of allocations served since the prior pass, then prunes each region's cached managed-memory bytes to its share of the global budget. It snapshots the completed interval in `region_t::m_last_maintenance_allocations` and `m_last_maintenance_cache_reuse_hits`, then resets only the interval counters. Regions with no interval allocations receive no cache allowance, and regions with no live allocations have their caches cleared. It returns false if a required virtual-memory decommit fails; failed objects remain allocated so maintenance can be retried. The byte budget counts committed managed-memory slots/pages, not metadata arena storage.

The top-level allocation and deallocation functions remain unfinished; the region cache and counters are currently exercised through the internal chunk/block operations.

Freeing a block decommits its committed pages, returns its metadata and slot to their free lists, and makes a previously full region active again. If decommit fails, the block and its region metadata remain allocated for retry.

