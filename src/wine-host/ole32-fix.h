#pragma once

/**
 * Work around a crash in Wine's `RevokeDragDrop()`.
 *
 * On Windows `RevokeDragDrop()` fails with `DRAGDROP_E_INVALIDHWND` when the
 * window belongs to another process. Wine (as of 11.23) misses that check and
 * dereferences the other process' `IDropTarget` pointer instead. JUCE plugins
 * that embed a WebView2 view (for instance the UADx plugins) hit this when
 * their editor closes, because the browser's windows live in another process.
 *
 * This redirects the function in ole32's export table, so every module loaded
 * after this call (i.e. the plugin) gets a version with the check. This must
 * thus be called before loading any plugins. No-op on 32-bit hosts.
 */
void install_revoke_drag_drop_fix() noexcept;
