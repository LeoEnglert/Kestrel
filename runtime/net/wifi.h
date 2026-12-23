/* Wi-Fi (KST-184): the runtime starts wpa_supplicant (ports/wifi, a static
 * system part in /system/lib) on the first wireless interface and talks to
 * it over its control socket. Networks and their passwords are kept in
 * /system/config/wifi/networks.conf, which no program can read
 * (kapi.c runtime_private): programs use the calls below through
 * kestrel.net.wifi (permission "settings").
 *
 * When the link is up (WPA handshake done), net.c asks for an address by
 * DHCP on it, as for a cable. */
#ifndef KESTREL_WIFI_H
#define KESTREL_WIFI_H

#include "core/core.h"
#include "sched/sched.h"

/* the "wifi" task: finds the interface, starts and watches wpa_supplicant */
void wifi_start(sched_t *s);

/* the wireless interface with a finished handshake: its name, MAC and an id
 * of the network (changes when it joins another one); false if none */
bool wifi_link(char ifname[16], u8 mac[6], char *net_id, usize id_cap);

/* One request (from a program, through kestrel.net.wifi). out gets text:
 *   "scan"                 starts a scan; "" (results after a few seconds)
 *   "list"                 "SIGNAL%\tSECURITY\tSAVED\tSSID\n" per network
 *                          seen, strongest first (SECURITY: open, WPA2,
 *                          WPA3, 802.1X; SAVED: 1 if remembered)
 *   "connect" a=SSID b=PW  joins (and remembers) a network; b is the
 *                          password ("" for open networks), or for
 *                          802.1X "user\npassword"
 *   "forget" a=SSID        forgets a remembered network
 *   "saved"                the remembered SSIDs, one per line
 *   "status"               "state=...\nssid=...\nsignal=...\nip=...\n"
 *                          (state: none, off, scanning, connecting,
 *                          connected, wrong-password)
 * Returns the length of out, or -errno (-ENODEV: no Wi-Fi). */
int wifi_request(const char *cmd, const char *a, const char *b, char *out, usize cap);

#endif
