#ifndef RETRO_LWIPOPTS_H
#define RETRO_LWIPOPTS_H
// Bare-metal, single owner (core 0), no OS, IPv4-only first drop.
#define NO_SYS                       1
#define SYS_LIGHTWEIGHT_PROT         0
#define LWIP_TIMERS                  1
#define LWIP_IPV4                    1
#define LWIP_IPV6                    0
#define LWIP_ARP                     1
#define LWIP_ETHERNET                1
#define LWIP_ICMP                    1
#define LWIP_UDP                     1
#define LWIP_TCP                     1
// One interactive Telnet session, plus small PCB headroom for closing or
// rejected connections. Keep all TCP queues bounded for the SRAM image.
#define TCP_MSS                      536
#define TCP_WND                      (2 * TCP_MSS)
#define TCP_SND_BUF                  (2 * TCP_MSS)
#define MEMP_NUM_TCP_PCB             3
#define MEMP_NUM_TCP_PCB_LISTEN      1
#define TCP_LISTEN_BACKLOG           1
#define MEMP_NUM_TCP_SEG             12
#define TCP_QUEUE_OOSEQ              0
#define CHECKSUM_GEN_TCP             1
#define CHECKSUM_CHECK_TCP           1
#define LWIP_DHCP                    1
#define LWIP_DNS                     1
#define LWIP_DHCP_GET_NTP_SRV        1
#define LWIP_DHCP_MAX_NTP_SERVERS    1
#define LWIP_RAW                     0
#define LWIP_NETCONN                 0
#define LWIP_SOCKET                  0
#define LWIP_AUTOIP                  0
#define LWIP_IGMP                    0
#define LWIP_NETIF_STATUS_CALLBACK   1
#define LWIP_NETIF_LINK_CALLBACK     1
#define LWIP_NETIF_HOSTNAME           1
#ifndef MEM_ALIGNMENT
#define MEM_ALIGNMENT                4
#endif
#define MEM_SIZE                     (12 * 1024)
#define PBUF_POOL_SIZE               12
#define PBUF_POOL_BUFSIZE            512
#define MEMP_NUM_PBUF                12
#define MEMP_NUM_UDP_PCB             4
#define ARP_QUEUEING                 1
#define ARP_QUEUE_LEN                3
#define ETHARP_TABLE_SIZE            8
#define LWIP_STATS                   0
#define LWIP_PERF                    0
#define LWIP_CHECKSUM_CTRL_PER_NETIF 0
#define CHECKSUM_GEN_IP              1
#define CHECKSUM_GEN_UDP             1
#define CHECKSUM_GEN_ICMP            1
#define CHECKSUM_CHECK_IP            1
#define CHECKSUM_CHECK_UDP           1
#define CHECKSUM_CHECK_ICMP          1
#endif
