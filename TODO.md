# TODO

## Pointer lookup (OK)

Resolve an address through the region lookup and slot array to a live chunk or block. 
Decide the contract for null, invalid and already-freed pointers.

## Blocks (OK)

Choose the chunk/block boundary, commit block pages and roll back on failure. 
Block creation currently creates metadata only.

## Empty chunks and regions

Decide whether to retain or reclaim them. 
Reclamation needs removal of a potentially non-head chunk from its singly linked list; 
unused-region reuse is not implemented.

Solution:

For regions the decision is that a region stays as it is, we don't reclaim empty regions. Once a region is empty, it remains allocated but unused, and this is Ok since there are no chunks and/or blocks that are occupying memory.

For chunks/blocks that become empty we maybe could add them to a cache list in the region, globally we can limit the amount of 'cached' empty chunks/blocks to avoid unbounded memory usage. Also when a region becomes empty, we can clear its cache of empty chunks/blocks to free memory.
Could we come up with a way to determine how active a region is which can influence how many chunks/blocks we cache?


## Tags

Implement storage and initialization/reset semantics. 
A 4096-item chunk needs up to 16 KiB for 32-bit tags, but array pools currently stop at 8 KiB. 
Also decide how set_tag, which returns void, reports allocation failure.

## Failure handling

In particular, block freeing can fail to decommit, whereas deallocate returns void.