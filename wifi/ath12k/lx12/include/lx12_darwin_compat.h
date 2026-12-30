/* HakiOS compatibility: the wifi/lx sources were written against the redwood-named
 * station ABI; this tree's sys/board/sta.h is the same ABI under darwin names. */
#ifndef _LX12_DARWIN_COMPAT_H
#define _LX12_DARWIN_COMPAT_H
#define REDWOOD_STA_ELEMENTS_MOST DARWIN_STA_ELEMENTS_MOST
#define REDWOOD_STA_OPEN          DARWIN_STA_OPEN
#define REDWOOD_STA_WPA2_PSK      DARWIN_STA_WPA2_PSK
#define REDWOOD_STA_JOINED        DARWIN_STA_JOINED
#define REDWOOD_STA_JOINING       DARWIN_STA_JOINING
#define REDWOOD_STA_SCANNING      DARWIN_STA_SCANNING
#define REDWOOD_STA_IDLE          DARWIN_STA_IDLE
#define redwood_sta_join          darwin_sta_join
#define redwood_sta_scan          darwin_sta_scan
#define redwood_sta_bss           darwin_sta_bss
#define redwood_sta_channel       darwin_sta_channel
#define redwood_sta_ops           darwin_sta_ops
#define redwood_sta_state         darwin_sta_state
#define REDWOOD_STA_CHANNEL_PASSIVE DARWIN_STA_CHANNEL_PASSIVE
#define REDWOOD_STA_CHANNEL_RADAR   DARWIN_STA_CHANNEL_RADAR
#endif
