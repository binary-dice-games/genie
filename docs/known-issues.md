# genie — Known Issues

## Reading an asset from another thread while it reloads

A reload (an asset rebuild, a script or tileset edit) rewrites the asset in
place, under the session's write lock and the asset's own `write_lock()`.
Everything on the render and tick path runs under the session lock, so it never
sees a reload half done. A thread that reads an asset without the session lock
must take `read_lock()`; `atlas_asset`'s accessors do not take it themselves,
so such a reader has to (`src/loading/scene_loader.cpp` does).

Not verified under ThreadSanitizer since that rule was written down
(spec/66_performance_and_cleanup_review, AST-3).
