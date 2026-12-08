# TODO

## Pointer lookup (OK)

Resolve an address through the region lookup and slot array to a live chunk or block. 
Decide the contract for null, invalid and already-freed pointers.

## Blocks (OK)

Choose the chunk/block boundary, commit block pages and roll back on failure.

## Empty chunks and cache policy

Regions are not reclaimed. An empty region remains mapped and allocated, and its cached chunks or blocks are governed by their cache classes rather than the region's live-allocation count.

Empty chunks and blocks are retained in global class-indexed caches when their class allowance and the global cached-byte limit permit it; otherwise their committed pages and metadata are released. Chunk cache classes are chunk configurations, while block cache classes are allocation bins. Cache lookup and list updates are O(1). Cache tuning and pruning run in a separate maintenance pass, not in `allocate` or `deallocate`.

Use simple, inspectable per-bin interval statistics rather than wall-clock age or a smoothed score:

- Track chunk and block allocations separately per bin. This activity distributes the global cache-byte budget across chunk-configuration and block-bin cache classes; chunk-configuration activity aggregates all bins using that configuration.
- Track cache bytes and allowances per cache class, not per region.
- Track cache-reuse hits separately as diagnostic counters; do not add them to allocation activity, since a cache hit is already an allocation.
- At maintenance, retain a snapshot of the just-finished interval for inspection, use its allocation counts to calculate class allowances and prune, then reset only the interval counters.
- If no bin had allocation activity in the interval, prune all cached objects. Empty regions do not receive special cache clearing; retention is determined only by class activity and the global budget.

Global class-indexed cache lists, per-bin interval statistics, and the explicit maintenance API are implemented and tested through the internal chunk/block operations. Top-level `allocate` and `deallocate` remain unfinished; wire those public paths to the O(1) cache lookup/reuse operations when implementing them.


## Tags

Implement storage and initialization/reset semantics. 
A 4096-item chunk needs up to 16 KiB for 32-bit tags, but array pools currently stop at 8 KiB. 
Also decide how set_tag, which returns void, reports allocation failure.

## Failure handling

In particular, block freeing can fail to decommit, whereas deallocate returns void.