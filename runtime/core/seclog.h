/* Security log (KST-73, the Event Viewer's Security log): what concerns the
 * computer's safety -- programs refused (signature, verifier), permissions
 * asked, given or refused, permission and account changes, sign-ins,
 * programs installed or removed, isolation faults. One line per event,
 * appended to /system/logs/security.log:
 *     DATE TIME \t TYPE \t CATEGORY \t PROGRAM \t WHAT
 * TYPE "success", "failure" or "info"; CATEGORY "Launch", "Permission",
 * "Policy", "Install", "Logon", "Accounts", "Isolation". Also in the system
 * log ("security"). Thread-safe; a short append per event. */
#pragma once

enum { K_SEC_INFO = 0, K_SEC_SUCCESS = 1, K_SEC_FAILURE = 2 };

void k_seclog(int type, const char *category, const char *prog, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
/* The log's last bytes (at most cap, starting at a line) into buf; returns the count. */
int k_seclog_read(char *buf, int cap);
