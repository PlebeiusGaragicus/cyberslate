/*
 * btd_stpbt.h — MT6631 /dev/stpbt HCI H4 transport and chipset vendor init for cyberslate-btd.
 */
#ifndef BTD_STPBT_H
#define BTD_STPBT_H

#include "btstack_chipset.h"
#include "hci_transport.h"

typedef struct {
	const char *dev_path;      /* default "/dev/stpbt" (or UNIX socket path via CYBERSLATE_BTD_HCI_SOCK) */
	const char *mac_path;      /* default "/proc/idme/bt_mac_addr" */
	const char *mfg_path;      /* default "/proc/idme/bt_mfg" */
	int         is_unix_sock;  /* 1 for host-test UNIX stream socket, 0 for /dev/stpbt chardev */
} btd_stpbt_config_t;

const hci_transport_t   *btd_stpbt_transport_instance(void);
const btstack_chipset_t *btd_mt6631_chipset_instance(void);

#endif
