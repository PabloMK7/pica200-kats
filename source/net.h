// The network server that drives the tool from a PC (net.c, remote.py), on with network=1 in pica200-kats.cfg.
#pragma once

#include <3ds/types.h>
#include <stdbool.h>
#include <stddef.h>

void net_init(const char* base_dir, const char* self); // self is the path of the running 3dsx, NULL when unknown
void net_update(void); // from the menus. Starts and ends the server as the configuration says
void net_set_running(bool on); // while tests run only their state and a stop are served
void net_exit(void);
bool net_leave_menus(void); // a request waits for the main menu
bool net_take_reload(void);
bool net_take_run(void);
bool net_take_stop(void);
bool net_restarting(void); // the tool has to end, the new one starts after it
u32 net_view_version(void); // changes when net_draw has something new
void net_draw(int y); // five lines of the top screen, what the server does and its traffic
