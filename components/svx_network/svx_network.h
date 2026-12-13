#ifndef SVX_NETWORK_H
#define SVX_NETWORK_H

#include <stdbool.h>

bool svx_network_start(const char *ssid, const char *password);
bool svx_network_is_connected(void);
bool svx_network_start_ap(const char *ssid);

#endif
