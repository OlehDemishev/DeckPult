// The choice of the active computer (D-022) between the link manager, the keyboard links and the screen. Used by the
// firmware and the simulator; loop task only.
#pragma once

#include "link/link_manager.h"

#ifdef __cplusplus
extern "C" {
#endif

// After link_manager_init(). `saved` is the stored choice (host_id, may be NULL); `save` stores a new one.
void computers_init(link_manager_t *links, const char *saved, void (*save)(const char *host_id));
// From link_manager_io_t.changed: which computers are there, which one gets the keyboard reports.
void computers_changed(void);

#ifdef __cplusplus
}
#endif
