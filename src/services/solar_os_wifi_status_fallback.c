/* SPDX-License-Identifier: Apache-2.0
 *
 * Wi-Fi status stand-in for boards without the `wifi` capability (for
 * example the ESP32-P4 QEMU board, which reaches the network over wired
 * Ethernet). The solar_os_wifi_* status API is the gate apps and core
 * services use before touching sockets, so on Wi-Fi-less boards it is
 * backed here by the same status-override mechanism the QEMU Ethernet
 * driver publishes through. Configuration and control entry points stay
 * unavailable: this file intentionally implements only the read-only
 * status surface.
 */

#include "solar_os_config.h"

#if !SOLAR_OS_PACKAGE_SERVICE_WIFI

#include <string.h>

#include "solar_os_wifi.h"

static solar_os_wifi_status_override_t wifi_status_override;

static bool wifi_has_override(void)
{
    return wifi_status_override != NULL;
}

void solar_os_wifi_set_status_override(solar_os_wifi_status_override_t fill)
{
    wifi_status_override = fill;
}

void solar_os_wifi_get_status(solar_os_wifi_status_t *status)
{
    if (status == NULL) {
        return;
    }

    memset(status, 0, sizeof(*status));
    status->state = SOLAR_OS_WIFI_STATE_OFF;

    const solar_os_wifi_status_override_t override = wifi_status_override;
    if (override != NULL && override(status)) {
        status->initialized = true;
        status->started = true;
        status->connected = true;
        status->has_ip = true;
        status->state = SOLAR_OS_WIFI_STATE_CONNECTED;
    }
}

void solar_os_wifi_get_status_text(char *buffer, size_t len)
{
    if (buffer == NULL || len == 0) {
        return;
    }

    solar_os_wifi_status_t status;
    solar_os_wifi_get_status(&status);

    if (status.state == SOLAR_OS_WIFI_STATE_CONNECTED && status.has_ip) {
        snprintf(buffer, len, "up %s", status.ip);
    } else {
        strlcpy(buffer, "off", len);
    }
}

bool solar_os_wifi_enabled_for_current_boot(void)
{
    return wifi_has_override();
}

#endif /* !SOLAR_OS_PACKAGE_SERVICE_WIFI */
