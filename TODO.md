# TODO

## Pointer lookup (OK)

Resolve an address through the region lookup and slot array to a live chunk or block. 
Decide the contract for null, invalid and already-freed pointers.

## Blocks (OK)

Choose the chunk/block boundary, commit block pages and roll back on failure.

## Empty chunks and regions

Regions are not reclaimed. Once maintenance clears an empty region's caches, it remains mapped and allocated with no occupied chunk or block slots.

Empty chunks and blocks are retained in region-local caches when the current per-region allowance and global cached-byte limit permit it; otherwise their committed pages and metadata are released. Cache tuning and pruning run in a separate maintenance pass, not in `allocate` or `deallocate`. When a region has no live allocations, maintenance clears its cached objects.

Use simple, inspectable per-region interval statistics rather than wall-clock age or a smoothed score:

- Track the number of allocations served by the region since the previous maintenance pass. This is the activity measure used to distribute the global cache-byte budget proportionally across regions.
- Track current live-allocation count and cached bytes so maintenance can detect empty regions and enforce each region's share.
- Track cache-reuse hits separately as a diagnostic counter; do not add them to allocation activity, since a cache hit is already an allocation.
- At maintenance, retain a snapshot of the just-finished interval for inspection, use its allocation counts to calculate quotas and prune, then reset only the interval counters. Live-allocation and cached-byte counts are current-state statistics and are not reset.
- If no region had allocation activity in the interval, prune all cached objects. Otherwise, a region with no activity receives no cache budget; a region with no live allocations is always emptied regardless of its interval activity.

Region-local cache lists, interval statistics and the explicit maintenance API are implemented and tested through the internal chunk/block operations. Top-level `allocate` and `deallocate` remain unfinished; wire those public paths to the region-cache lookup/reuse operations when implementing them.


## Tags

Implement storage and initialization/reset semantics. 
A 4096-item chunk needs up to 16 KiB for 32-bit tags, but array pools currently stop at 8 KiB. 
Also decide how set_tag, which returns void, reports allocation failure.

## Failure handling

In particular, block freeing can fail to decommit, whereas deallocate returns void.