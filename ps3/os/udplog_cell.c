// UDP log to the PC through PSL1GHT's net library, in debug builds (PS3_UDPLOG). See udplog.h.
#include "udplog.h"
#include "sync.h"

#include <arpa/inet.h>
#include <net/net.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/systime.h>
#include <sysmodule/sysmodule.h>

#ifdef PS3_UDPLOG
#ifndef PS3_LOG_IP
#define PS3_LOG_IP "192.168.178.99"
#endif
#define PS3_LOG_PORT 18194

#define RING 0x10000 // bytes
#define LINE 1024 // at most
#define PERIOD 4000 // us
#define PRIORITY (PS_PRIORITY_GAME + 50)

static int sock = -1;
static struct sockaddr_in addr;

// A sendto takes 0.4 ms on the PS3, so a thread of its own does it: a scene that opened 100 files stood still for 45 ms. Lines wait
// here, each after its length in two bytes. put and sent count all bytes; put changes with put_lock held, sent with send_lock.
// A crash loses the lines of the last PERIOD.
static unsigned char ring[RING];
static unsigned put, sent;
static PsMutex put_lock = PS_MUTEX_INIT, send_lock = PS_MUTEX_INIT;
static bool threaded;

static void ring_copy_in(unsigned at, const void* src, unsigned n)
{
    const unsigned first = RING - at % RING < n ? RING - at % RING : n;

    memcpy(ring + at % RING, src, first);
    memcpy(ring, (const unsigned char*) src + first, n - first);
}

static void ring_copy_out(void* dst, unsigned at, unsigned n)
{
    const unsigned first = RING - at % RING < n ? RING - at % RING : n;

    memcpy(dst, ring + at % RING, first);
    memcpy((unsigned char*) dst + first, ring, n - first);
}

// False when no line waits.
static bool send_one(void)
{
    static char line[LINE];
    unsigned char size[2];
    unsigned n;

    ps_mutex_lock(&send_lock);
    if (__atomic_load_n(&put, __ATOMIC_ACQUIRE) == sent) {
        ps_mutex_unlock(&send_lock);
        return false;
    }
    ring_copy_out(size, sent, 2);
    n = size[0] << 8 | size[1];
    ring_copy_out(line, sent + 2, n);
    __atomic_store_n(&sent, sent + 2 + n, __ATOMIC_RELEASE);
    sendto(sock, line, n, 0, (struct sockaddr*) &addr, sizeof(addr));
    ps_mutex_unlock(&send_lock);
    return true;
}

static void sender(void* arg)
{
    (void) arg;
    ps_thread_set_priority(PRIORITY);
    for (;;) {
        while (send_one()) {
        }
        sysUsleep(PERIOD);
    }
}

// With put_lock.
static void add(const char* text, unsigned n)
{
    unsigned char size[2];

    if (sock < 0 || n == 0) {
        return;
    }
    n = n < LINE ? n : LINE;
    // Full: the sender does not get to run, and the caller does its work.
    while (RING - (put - __atomic_load_n(&sent, __ATOMIC_ACQUIRE)) < n + 2) {
        send_one();
    }
    size[0] = (unsigned char) (n >> 8);
    size[1] = (unsigned char) n;
    ring_copy_in(put, size, 2);
    ring_copy_in(put + 2, text, n);
    __atomic_store_n(&put, put + 2 + n, __ATOMIC_RELEASE);
    if (!threaded) {
        send_one();
    }
}
#endif

// Retail builds start the net library only: the netplay's socket needs it (link_cell.c).
void ps3_log_init(void)
{
    sysModuleLoad(SYSMODULE_NET);
    netInitialize();
#ifdef PS3_UDPLOG
    sock = socket(AF_INET, SOCK_DGRAM, 0);
    memset(&addr, 0, sizeof(addr));
    // PSL1GHT has a BSD sin_len; sendto fails with ENOENT when it stays 0.
    addr.sin_len = sizeof(addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons(PS3_LOG_PORT);
    addr.sin_addr.s_addr = inet_addr(PS3_LOG_IP);
    threaded = threaded || ps_thread_start(sender, NULL, "log") == 0;
#endif
}

void ps3_log(const char* fmt, ...)
{
#ifdef PS3_UDPLOG
    static char buf[LINE];
    va_list ap;
    int len;

    ps_mutex_lock(&put_lock);
    va_start(ap, fmt);
    len = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (len > (int) sizeof(buf) - 1) {
        len = sizeof(buf) - 1;
    }
    if (len > 0) {
        add(buf, (unsigned) len);
    }
    ps_mutex_unlock(&put_lock);
#endif
}

void ps3_log_text(const char* text, int len)
{
#ifdef PS3_UDPLOG
    if (len > 0) {
        ps_mutex_lock(&put_lock);
        add(text, (unsigned) len);
        ps_mutex_unlock(&put_lock);
    }
#endif
}

void ps3_log_flush(void)
{
#ifdef PS3_UDPLOG
    while (sock >= 0 && send_one()) {
    }
#endif
}
