#include "computers.h"

#include <stdio.h>

#include "deck_ui.h"
#include "hid/hid_link.h"

_Static_assert(DECK_UI_COMPUTERS >= LINK_COUNT, "every link may lead to another computer");
_Static_assert(HID_BLE_LINKS == LINK_BLE_COUNT, "a Bluetooth connection carries keys and data");

static struct {
    link_manager_t *links;
    void (*save)(const char *host_id);
    link_host_t hosts[LINK_COUNT];  // as shown: a tap means one of these
    int count;
} s;

static void choose(int index) {
    if (index < 0 || index >= s.count) return;
    char id[sizeof(s.hosts[0].id)];
    snprintf(id, sizeof(id), "%s", s.hosts[index].id);  // the list changes below
    link_manager_choose(s.links, id);
    if (s.save) s.save(id);
}

void computers_init(link_manager_t *links, const char *saved, void (*save)(const char *host_id)) {
    s.links = links;
    s.save = save;
    s.count = 0;
    deck_ui_on_choose_computer(choose);
    link_manager_choose(links, saved);
}

void computers_changed(void) {
    if (!s.links) return;
    const char *names[LINK_COUNT];
    int active = 0;
    s.count = link_manager_hosts(s.links, s.hosts);
    for (int i = 0; i < s.count; i++) {
        names[i] = s.hosts[i].name;
        if (s.hosts[i].active) active = i;
    }
    deck_ui_set_computers(names, s.count, active);
    uint32_t ble = 0;
    for (int i = 0; i < LINK_BLE_COUNT; i++)
        if (link_manager_hid_allowed(s.links, (link_id_t)(LINK_BLE + i))) ble |= 1u << i;
    hid_link_allow(link_manager_hid_allowed(s.links, LINK_USB), ble);
}
