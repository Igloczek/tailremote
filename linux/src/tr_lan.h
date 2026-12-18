#pragma once

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

bool tr_lan_port_range(const char *text, uint16_t *low, uint16_t *high);

/* Gather physical LAN candidates. Tailscale's CurAddr is a ranking hint only. */
size_t tr_lan_candidates(const char *cur_addr, char out[][64], size_t capacity);
