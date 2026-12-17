/*
 * asteroids_atd: an AT proxy between HarmonyOS's RIL vendor library and the Qualcomm modem.
 *
 * riladapter_host loads OpenHarmony's reference AT vendor library (libril_vendor.z.so, telephony_ril_adapter
 * services/vendor; ours is built by build-ril-vendor.sh), written for Huawei's Balong modems: next to 3GPP
 * 27.007/27.005 commands it sends Huawei ones (^HCSQ, ^SYSINFOEX, ^MONSC, ^MONNC, ^CURCEX, ^SIMST, ^TIME...), which the
 * Qualcomm modem answers with ERROR. This proxy gives the library a pty (a symlink, /dev/asteroids-at by default, set
 * as const.telephony.ril.attty.path), passes 3GPP commands through to the modem line by line, and answers the Huawei
 * ones itself, from 3GPP queries where they report state. Registration answers are rewritten into the form the library
 * parses, with LTE's packet registration (+CEREG) as +CGREG and 27.007 access technologies as the library's; signal
 * strength comes from Qualcomm's $QCRSRP?/$QCRSRQ? and +CSQ, as the modem refuses +CESQ.
 *
 * Reports to the library come from a status watch on slot 1 (see SAFETY_WATCH_MS): SIM state as ^SIMST, registration as
 * +CREG/+CGREG, signal as ^HCSQ, voice calls as ^CCALLSTATE, each on a change; the modem's QMI voice call events start
 * a round at once (see VOICE_SERVICE). The modem's $QCSIMSTAT reports also become ^SIMST. +CLCC answers lose the
 * modem's data bearers, ATH becomes +CHUP, and releasing a ringing call (+CHLD=1x) becomes a rejection. Incoming SMS are fetched from
 * the modem's storage and handed over as +CMT. Data calls (Balong's ^NDISDUP) run asteroids_data (see DataCommand).
 *
 * Two SIM slots: the modem's AT ports each serve one subscription ($QCSIMAPP). Slot 1's commands go to the first port
 * (/dev/at_mdm0), slot 2's, which our library sends as "#1#AT...", to the second (/dev/smd8), bound to SUB2 at open.
 * Unsolicited reports from the second port are only logged: the library would take them for slot 1's.
 *
 * Runs as a HarmonyOS init service (asteroids-desktop.cfg) as root: it makes the link in /dev and gives the pty to
 * radio. Logs to /data/local/tmp/asteroids-atd.log, long digit and hex runs (IMEI, PDUs) masked.
 * Usage: asteroids_atd [slot 1 port] [link] [slot 2 port]
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include "libqrtr.h"

#define RADIO_UID 1001
#define RADIO_GID 1001
#define LOG_PATH "/data/local/tmp/asteroids-atd.log"
#define CMD_TIMEOUT_MS 15000
#define SLOTS 2
#define SLOT_TAG "#1#"

struct Port {
    const char *path;
    const char *bind; /* the subscription command sent at open */
    int bound;        /* the modem took it: early in its boot SUB2 refuses (ERROR), so it is retried */
    int fd;
    char buf[4096];
    size_t len;
    int closed;       /* it went down once: the modem restarted */
};
static struct Port g_ports[SLOTS] = {
    { "/dev/at_mdm0", "AT$QCSIMAPP=0", 0, -1, { 0 }, 0, 0 },
    { "/dev/smd8", "AT$QCSIMAPP=1", 0, -1, { 0 }, 0, 0 },
};
static const char *g_linkPath = "/dev/asteroids-at";
static FILE *g_log;
static int g_pty = -1;

/* The command in flight (the library's, forwarded, or an internal query for a synthesized answer) and its port; DATA is
 * the library's AT^NDISDUP while its data call comes up. */
enum { IDLE, CLIENT, INTERNAL, DATA };
static int g_state = IDLE;
static int g_port;
static long long g_deadline;
static int g_pduPort = -1; /* after "> ": the library's bytes go to that port as they are, up to Ctrl-Z or Esc */
/* Without a SIM the modem's AT processor has no subscription and answers registration and operator queries with
 * a bare ERROR: those get the "not registered, no operator" answer instead (with a SIM the modem's own goes through). */
static const char *g_fallback;
/* The modem answers +CGSN with the IMEI line but no final result: the IMEI line completes it. */
static int g_imei;
static long long g_swallowOkUntil;
/* +CGMR's version line has no prefix, and the library keeps only prefixed lines: it gets "+CGMR: ". Like +CGSN,
 * no final result follows. */
static int g_cgmr;
/* The library's +CPIN? on slot 1, passed through: its answer is what the library knows of the SIM (see BuildCreg). */
static int g_cpin;

/* Internal queries: a list of commands, their answer lines collected, then a builder makes the reply. */
#define MAX_LINES 40
static const char *g_queries[12];
static int g_queryIndex, g_queryCount;
static char g_lines[MAX_LINES][512]; /* an SMS PDU line is up to ~380 hex digits */
static int g_lineCount;
static void (*g_build)(void);
/* The status watch on slot 1: in each round the proxy queries the modem itself and sends the library the
 * reports it knows, on a change only. The modem's own reports don't cover it: it has no ^SIMST, reports LTE's packet
 * registration only in +CEREG, sends no signal reports, and a card reset (the modem does one after activating a SIM,
 * as it loads the carrier's configuration) clears its report settings. The modem's QMI indications (voice, SMS,
 * network, SIM) start a round when something changed; the timer is a safety net behind them (SAFETY_WATCH_MS) while
 * telephony wants signal or network reports and off when it wants neither (see g_filter); during a call it is
 * CALL_WATCH_MS. */
#define SAFETY_WATCH_MS 60000
#define CALL_WATCH_MS 1000
#define NEVER (1LL << 62)
/* Telephony's notification filter, from the library as AT^ASTFILTER=<filter> (core_service's DeviceStateHandler,
 * set on screen, charging and power-save changes): bit 0 signal strength, bit 1 network state. -1 until told: as if
 * both were wanted. */
#define FILTER_SIGNAL 1
#define FILTER_NETWORK 2
static int g_filter = -1;
static int WatchWanted(void)
{
    return g_filter < 0 || (g_filter & (FILTER_SIGNAL | FILTER_NETWORK)) != 0;
}

static int g_watch; /* the internal query in flight is the watch's: nothing goes to the library but its reports */
static long long g_nextWatch;
static int g_lastSim = -1, g_lastLevel = -1;
/* The modem forgets the library's report and SMS settings when it resets the card (after the first activation, about
 * 38 s into boot, after the library's init): once the SIM is back, the proxy sends them again (see Reapply). */
static int g_libraryUp, g_reapply;
/* A modem restart brings the modem back in low power mode with all of that forgotten; the library knows nothing of it
 * (Android's qcril sets the radio power again). The library's last AT+CFUN goes again once slot 1's port is back. */
static char g_cfun[24];
static int g_restoreCfun;
/* Incoming SMS: the modem stores them in its own memory (ME, the library's receive storage) instead of routing them
 * as +CMT. The proxy asks for that (+CNMI mt 1, see HandleCommand and Reapply): this modem sends no unsolicited codes
 * to at_mdm0 (not even RING), so with mt 2 a routed +CMT was never seen nor acknowledged (+CSMS=1) and nothing was
 * stored (firmware of 2026-11-06). The watch counts them (+CPMS?); one at a time they are read (+CMGL) and handed to the
 * library as +CMT, and deleted once the library acknowledges it (+CNMA=1, sent after telephony has kept the message;
 * the proxy answers that itself). A message the library refuses (+CNMA=2) or doesn't acknowledge stays. */
#define SMS_ACK_MS 60000
static int g_smsWaiting;          /* messages in ME, from the last round */
static int g_smsIndex = -1;       /* the message handed to the library, until acknowledged */
static long long g_smsDeadline;   /* after this an unacknowledged message is handed over again */
static int g_smsDelete = -1;      /* acknowledged: delete it on the next idle moment */
/* The modem's messaging service (WMS, QMI service 5) reports each stored message at once (EVENT_REPORT_IND: storage,
 * index), seconds before the watch's +CPMS? count would: those are read there (RAW_READ), handed over the same way and
 * deleted there (DELETE) once telephony kept them. Messages stored while nobody listened come from a LIST at start.
 * The routes stay as +CNMI mt 1 left them (store and notify, ME = WMS's NV); nothing global is set. The watch's
 * +CPMS?/+CMGL path stays as a fallback for a message WMS has not reported SMS_POLL_GRACE_MS after the poll saw it; the
 * log says which path delivered each message. */
#define WMS_SERVICE 5
#define WMS_EVENT_REPORT 0x01 /* request (set) and indication */
#define WMS_RAW_READ 0x22
#define WMS_DELETE 0x24
#define WMS_LIST_MESSAGES 0x31
#define WMS_STORAGE_NV 1
#define WMS_MODE_GW 1
#define SMS_POLL_GRACE_MS 10000
#define SMS_SET 32
static unsigned int g_wmsNode, g_wmsPort;
static int g_wmsUp;
static int g_wmsQueue[SMS_SET], g_wmsQueued;     /* reported, not yet handed over */
static int g_wmsKnown[SMS_SET], g_wmsKnownCount; /* reported, until deleted: the poll leaves these alone */
static int g_wmsReading = -1;                    /* RAW_READ in flight */
static int g_wmsReady = -1;                      /* read, waiting for an idle moment on the AT line */
static char g_wmsPdu[2 * 512 + 1];
static int g_wmsTpduLen;
static int g_smsFromWms;                         /* g_smsIndex came from WMS (deleted there) */
static int g_pollSeen[SMS_SET], g_pollSeenCount; /* listed by the poll, and since when */
static long long g_pollSeenAt[SMS_SET];
static void WmsDelete(int index);
static void WmsList(void);

static int IndexIn(const int *set, int n, int index)
{
    for (int i = 0; i < n; i++)
        if (set[i] == index)
            return i;
    return -1;
}

static void IndexAdd(int *set, int *n, int index)
{
    if (IndexIn(set, *n, index) < 0 && *n < SMS_SET)
        set[(*n)++] = index;
}

static void IndexDel(int *set, int *n, int index)
{
    int i = IndexIn(set, *n, index);
    if (i >= 0) {
        memmove(set + i, set + i + 1, (size_t)(*n - i - 1) * sizeof(*set));
        (*n)--;
    }
}

/* How long the poll has seen a message that WMS hasn't reported. */
static long long PollSeenFor(int index, long long now)
{
    int i = IndexIn(g_pollSeen, g_pollSeenCount, index);
    if (i >= 0)
        return now - g_pollSeenAt[i];
    if (g_pollSeenCount < SMS_SET) {
        g_pollSeen[g_pollSeenCount] = index;
        g_pollSeenAt[g_pollSeenCount++] = now;
    }
    return 0;
}

static void PollSeenForget(int index)
{
    int i = IndexIn(g_pollSeen, g_pollSeenCount, index);
    if (i >= 0) {
        g_pollSeenCount--;
        g_pollSeen[i] = g_pollSeen[g_pollSeenCount];
        g_pollSeenAt[i] = g_pollSeenAt[g_pollSeenCount];
    }
}
static char g_lastCs[128], g_lastPs[128], g_lastRat[16];
/* Slot 1's state for the Android container's RIL (common/anco/vril), written after each watch round to STATE_PATH
 * (root only): the watch's answers, and what the library reads through the proxy that the watch doesn't (the IMSI,
 * the ICCID's EF, the IMEI, the operator's long name). */
#define STATE_PATH "/data/asteroids/modem-state"
static char g_imsi[32], g_iccid[64], g_opLong[64], g_imeiValue[32];
static int g_wantImsi, g_wantIccid;
/* Voice calls as "id,stat;" from +CLCC: the library learns of call changes from Huawei's ^CCALLSTATE, on which it
 * reads the call list again; the modem sends nothing of the kind. */
static char g_lastCalls[128];
/* The modem sends no unsolicited codes on any AT channel (at_mdm0, smd7, smd11: silent through incoming calls,
 * 2026-12-16), so without help an incoming call waited for the next idle watch round, up to 5 s. Its voice service
 * (QMI service 9 over QRTR) does report every call state change at once (ALL_CALL_STATUS_IND): the proxy registers
 * for those (a per-client setting, nothing global) and runs the watch round on each one. */
#define VOICE_SERVICE 9
#define VOICE_INDICATION_REGISTER 0x03
#define VOICE_ALL_CALL_STATUS_IND 0x2e
static int g_qrtr = -1;
static unsigned int g_voiceNode, g_voicePort;
static int g_voiceUp;
/* Registration, access technology, operator and signal from the modem's network service (NAS, QMI service 3): its
 * system info, serving system and PLMN name indications start the watch round at once (within NAS_DELAY_MS, so a
 * burst of them costs one round); its signal info indication fires where telephony's signal bars change (thresholds
 * from OpenHarmony core_service's 5-bar tables, see NasRegister) and forces a signal report. The watch's AT answers
 * stay what the library is told. */
#define NAS_SERVICE 3
#define NAS_REGISTER_INDICATIONS 0x03
#define NAS_SERVING_SYSTEM_IND 0x24
#define NAS_SYS_INFO_IND 0x4e
#define NAS_CONFIG_SIG_INFO 0x50
#define NAS_SIG_INFO_IND 0x51
#define NAS_PLMN_NAME_IND 0x61
#define NAS_DELAY_MS 100
static unsigned int g_nasNode, g_nasPort;
static int g_nasUp;
/* Events per service since the last summary line (every QMI_SUMMARY_MS): the AP wake-ups they cost. */
#define QMI_SUMMARY_MS (15 * 60 * 1000)
static int g_evVoice, g_evWms, g_evNas, g_evSig, g_watchRounds;
static long long g_nextSummary;
static void NasIndications(int on);
/* The SIM's state from the modem's card service (UIM, QMI service 11): its card status indication starts a round,
 * which reads +CPIN? as before. asteroids_uim, the card's activator, is another client of the same service. */
#define UIM_SERVICE 11
#define UIM_REGISTER_EVENTS 0x2e
#define UIM_STATUS_CHANGE_IND 0x32
static unsigned int g_uimNode, g_uimPort;
static int g_uimUp, g_evSim;
/* Mobile data: the library speaks Balong's NDIS commands. Its contexts (AT+CGDCONT, with AT^AUTHDATA's credentials)
 * are kept here, away from the modem's own (LTE attach, IMS); AT^NDISDUP=<cid>,1 runs asteroids_data on the
 * context's APN and IP type, which brings up the call's rmnet_data interface and prints the network's settings;
 * AT+CGACT? and AT^DHCP=<cid> report the call from them, and telephony's netmanager configures the interface. Up to
 * DATA_CALLS calls at once (the internet, MMS...), call slot i on mux i + 1 (rmnet_data<i>). When the network drops
 * one the library hears ^DATADISCONN and reads the context list again. */
#define DATA_TOOL "/system/bin/asteroids_data"
#define DATA_LOG "/data/local/tmp/asteroids-data.log"
#define DATA_SETUP_MS 45000
#define DATA_CIDS 11
#define DATA_CALLS 4
static char g_ctxType[DATA_CIDS + 1][16], g_ctxApn[DATA_CIDS + 1][100], g_ctxUser[DATA_CIDS + 1][64],
    g_ctxPassword[DATA_CIDS + 1][64];
static int g_ctxAuth[DATA_CIDS + 1];
struct DataCall {
    int cid, pid, fd, up;
    char out[1024];
    size_t outLen;
    char dhcp[512];
};
static struct DataCall g_calls[DATA_CALLS];
static int g_dataPending = -1; /* the call whose AT^NDISDUP the library waits on (state DATA) */

/* Call audio: the PAL server (platform/qcom/audio/sheng/pal_server.c, in /android) opens the modem's voice stream while a call
 * exists; the audio flows between the modem and the ADSP. Its socket protocol is sheng's (protocol.h). */
#define PAL_SOCKET "sheng.pal.pcm.v1"
#define PAL_MAGIC 0x53415031u
#define PAL_VOICE_START 100
#define PAL_VOICE_STOP 101
#define PAL_DEVICE_OUT_HANDSET 2
#define PAL_DEVICE_IN_HANDSET_MIC 27
#define VSID_SUB1 0x11C05000u
static void Log(const char *fmt, ...);
static int g_voiceOn = -1; /* unknown at start: the first round stops a stream a previous run may have left */

static int PalRequest(uint32_t op, uint32_t arg0, uint32_t arg1)
{
    struct { uint32_t magic, op, bytes, sequence, arg0, arg1; } req = { PAL_MAGIC, op, 0, 1, arg0, arg1 };
    struct { uint32_t magic, sequence; int32_t rc; uint32_t bytes; uint64_t frames; } reply = { 0 };
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    struct timeval tv = { 3, 0 };
    int rc = -1;
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -errno;
    memcpy(addr.sun_path + 1, PAL_SOCKET, sizeof(PAL_SOCKET) - 1);
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    if (connect(fd, (struct sockaddr *)&addr, offsetof(struct sockaddr_un, sun_path) + sizeof(PAL_SOCKET)) == 0 &&
        send(fd, &req, sizeof(req), MSG_NOSIGNAL) == sizeof(req) && recv(fd, &reply, sizeof(reply), 0) >= 12)
        rc = reply.rc;
    else
        rc = -errno;
    close(fd);
    return rc;
}

static void CallAudio(int on)
{
    if (on == g_voiceOn)
        return;
    int rc = on ? PalRequest(PAL_VOICE_START, PAL_DEVICE_OUT_HANDSET | PAL_DEVICE_IN_HANDSET_MIC << 16, VSID_SUB1)
                : PalRequest(PAL_VOICE_STOP, 0, 0);
    Log("call audio %s: %d", on ? "on" : "off", rc);
    g_voiceOn = on;
}

static char g_clientBuf[4096];
static size_t g_clientLen;
/* Library commands that arrive while one is in flight (it waits for each answer, but its init sends a burst). */
static char g_queue[16][512];
static int g_queueHead, g_queueTail;

static int PortCommand(int fd, const char *cmd);
static void Finish(void);

static long long NowMs(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void Log(const char *fmt, ...)
{
    char buf[1024];
    char out[1024];
    va_list ap;
    size_t i, j, k;

    if (g_log == NULL)
        return;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    /* Mask runs of 10+ digits and 16+ hex digits: IMEI, IMSI, ICCID, phone numbers, PDUs. */
    for (i = 0, j = 0; buf[i] != '\0' && j < sizeof(out) - 8;) {
        for (k = i; isxdigit((unsigned char)buf[k]); k++)
            ;
        int digits = 1;
        for (size_t m = i; m < k; m++)
            digits &= isdigit((unsigned char)buf[m]) != 0;
        if (k - i >= 16 || (digits && k - i >= 10)) {
            j += snprintf(out + j, sizeof(out) - j, "<%zu>", k - i);
            i = k;
        } else if (k > i) {
            while (i < k && j < sizeof(out) - 8)
                out[j++] = buf[i++];
        } else {
            out[j++] = buf[i++];
        }
    }
    out[j] = '\0';
    fprintf(g_log, "%lld %s\n", NowMs(), out);
    fflush(g_log);
}

static void WriteAll(int fd, const char *s, size_t n)
{
    while (n > 0 && fd >= 0) {
        ssize_t w = write(fd, s, n);
        if (w < 0) {
            if (errno == EINTR || errno == EAGAIN)
                continue;
            return;
        }
        s += w;
        n -= (size_t)w;
    }
}

static void ToClient(const char *line)
{
    Log("<< %s", line);
    WriteAll(g_pty, "\r\n", 2);
    WriteAll(g_pty, line, strlen(line));
    WriteAll(g_pty, "\r\n", 2);
}

/* An incoming SMS for the library: the +CMT header and its PDU in one write. The library's reader returns the header
 * as a pointer into its line buffer and then reads the PDU; when the PDU was not in that buffer yet it read it over the
 * header, took the PDU for an unknown report and dropped the message (no ack: telephony never saw it; 2026-12-17,
 * about one message in two). patch-ril-vendor.py's sms_reader fixes the library; this keeps the two together anyway. */
static void ToClientSms(const char *header, const char *pdu)
{
    char buf[1200];
    int n = snprintf(buf, sizeof(buf), "\r\n%s\r\n\r\n%s\r\n", header, pdu);
    Log("<< %s", header);
    Log("<< %s", pdu);
    if (n > 0 && n < (int)sizeof(buf))
        WriteAll(g_pty, buf, n);
}

static int ToModem(int port, const char *cmd)
{
    if (g_ports[port].fd < 0)
        return -1;
    if (!g_watch)
        Log("-%d> %s", port + 1, cmd);
    WriteAll(g_ports[port].fd, cmd, strlen(cmd));
    WriteAll(g_ports[port].fd, "\r", 1);
    return 0;
}

static int IsFinal(const char *line)
{
    return !strcmp(line, "OK") || !strcmp(line, "ERROR") || !strcmp(line, "NO CARRIER") ||
           !strcmp(line, "NO ANSWER") || !strcmp(line, "BUSY") || !strcmp(line, "NO DIALTONE") ||
           !strncmp(line, "+CME ERROR:", 11) || !strncmp(line, "+CMS ERROR:", 11) || !strcmp(line, "CONNECT");
}

static const char *FindLine(const char *prefix)
{
    for (int i = 0; i < g_lineCount; i++) {
        if (!strncmp(g_lines[i], prefix, strlen(prefix)))
            return g_lines[i];
    }
    return NULL;
}

/* Registration, "+CxREG: [n,]stat[,"lac","ci"[,act]]" (27.007; +CEREG's area is a TAC). */
struct Reg {
    int stat;
    char lac[16], ci[16];
    int act;
};

static int Registered(int stat)
{
    return stat == 1 || stat == 5;
}

/* The modem's answer to a registration query (it carries the n). */
static int ParseReg(const char *line, struct Reg *r)
{
    const char *p = line != NULL ? strchr(line, ':') : NULL;
    memset(r, 0, sizeof(*r));
    r->act = -1;
    return p != NULL && sscanf(p + 1, " %*d,%d,\"%15[^\"]\",\"%15[^\"]\",%d", &r->stat, r->lac, r->ci, &r->act) >= 1;
}

/* Packet registration: +CGREG covers GSM and UMTS only; on LTE the modem reports it in +CEREG, which the library never
 * asks for. Area, cell and access technology come from +CREG where the modem's +CEREG reporting leaves them out. */
static void PsReg(struct Reg *ps)
{
    struct Reg cs, eps;
    ParseReg(FindLine("+CGREG:"), ps);
    ParseReg(FindLine("+CREG:"), &cs);
    if (ParseReg(FindLine("+CEREG:"), &eps) && Registered(eps.stat) && !Registered(ps->stat)) {
        *ps = eps;
        if (ps->act < 0)
            ps->act = 7;
    }
    if (ps->lac[0] == '\0') {
        memcpy(ps->lac, cs.lac, sizeof(ps->lac));
        memcpy(ps->ci, cs.ci, sizeof(ps->ci));
    }
    if (ps->act < 0)
        ps->act = cs.act;
}

/* 27.007 AcT to the library's HRilActTech: 0-7 are the same; E-UTRAN on a 5G core (9, 10) and E-UTRA-NR dual
 * connectivity (13, NSA) are LTE to it (7), NR (11, 12) is 19. */
static int HrilAct(int act)
{
    if (act == 9 || act == 10 || act == 13)
        return 7;
    if (act == 11 || act == 12)
        return 19;
    return act >= 0 && act <= 7 ? act : 0;
}

/* The library takes "n,stat,lac,ci,act" as an answer and "stat,lac,ci,act" as a report. (Its 5G form adds
 * ",nr available,EN-DC available,DC-NR restricted"; with 1,1,0 on act 13 telephony's display type became NR, but
 * SceneBoard then drew no type label at all, so LTE cells report as LTE.) */
static void FormatReg(char *out, size_t size, const char *prefix, const struct Reg *r, int answer)
{
    snprintf(out, size, "%s %s%d,\"%s\",\"%s\",%d", prefix, answer ? "2," : "", r->stat, r->lac[0] ? r->lac : "0",
        r->ci[0] ? r->ci : "0", HrilAct(r->act));
}

/* The watch reports a change against what the library last heard, its own answers included: the library's query
 * can catch a moment the watch didn't (the card reset after activation reads as not registered for a few ms), and
 * with only the watch's view the library would keep that answer. */
static void BuildCreg(void)
{
    struct Reg r;
    char reply[128];
    ParseReg(FindLine("+CREG:"), &r);
    FormatReg(reply, sizeof(reply), "+CREG:", &r, 1);
    ToClient(reply);
    ToClient("OK");
    FormatReg(g_lastCs, sizeof(g_lastCs), "+CREG:", &r, 0);
}

static void BuildCgreg(void)
{
    struct Reg r;
    char reply[128];
    PsReg(&r);
    FormatReg(reply, sizeof(reply), "+CGREG:", &r, 1);
    ToClient(reply);
    ToClient("OK");
    FormatReg(g_lastPs, sizeof(g_lastPs), "+CGREG:", &r, 0);
}

/* ^SYSINFOEX: <srv_status>,<srv_domain>,<roam>,<sim_state>,<lock>,<sysmode>,<name>,<submode>,<name> from
 * +CPIN?, +CREG?/+CGREG?/+CEREG? and +COPS?'s access technology. srv_status 0 no service, 2 normal; sim_state 1 valid,
 * 255 absent; sysmode 3 GSM, 5 WCDMA, 6 LTE, 7 NR (Huawei's numbering). */
static void BuildSysinfoex(void)
{
    const char *cpin = FindLine("+CPIN:");
    const char *creg = FindLine("+CREG:");
    const char *cops = FindLine("+COPS:");
    int sim = (cpin != NULL && strstr(cpin, "READY") != NULL) ? 1 : 255;
    int cs = 0, ps = 0, n, act = -1;
    char oper[64];
    if (creg != NULL)
        sscanf(creg, "+CREG: %d,%d", &n, &cs);
    struct Reg psReg;
    PsReg(&psReg);
    ps = psReg.stat;
    if (cops != NULL && sscanf(cops, "+COPS: %d,%d,\"%63[^\"]\",%d", &n, &n, oper, &act) != 4)
        act = -1;
    int csOn = cs == 1 || cs == 5, psOn = ps == 1 || ps == 5;
    int srv = (csOn || psOn) ? 2 : 0;
    int domain = csOn && psOn ? 3 : csOn ? 1 : psOn ? 2 : 0;
    int roam = cs == 5 || ps == 5;
    int sysmode = 0, submode = 0;
    const char *name = "";
    /* +COPS AcT (27.007): 7, 9, 10 E-UTRAN; 13 E-UTRA-NR dual connectivity (NSA 5G, voice on LTE); 11, 12 NR (SA).
     * Submodes are the library's HRilVoiceSubMode: GSM 1, WCDMA 41, LTE 101, NR 103. */
    if (srv && (act == 7 || act == 9 || act == 10 || act == 13)) {
        sysmode = 6, submode = 101, name = "LTE";
    } else if (srv && (act == 11 || act == 12)) {
        sysmode = 7, submode = 103, name = "NR";
    } else if (srv && (act == 2 || act == 4 || act == 5 || act == 6)) {
        sysmode = 5, submode = 41, name = "WCDMA";
    } else if (srv && act >= 0) {
        sysmode = 3, submode = 1, name = "GSM";
    }
    char reply[160];
    snprintf(reply, sizeof(reply), "^SYSINFOEX: %d,%d,%d,%d,,%d,\"%s\",%d,\"%s\"", srv, domain, roam, sim, sysmode,
        name, submode, name);
    ToClient(reply);
    ToClient("OK");
}

/* Signal strength from what this modem answers (+CESQ is ERROR here), by +COPS?'s access technology: LTE from
 * $QCRSRP? and $QCRSRQ? (serving cell first: PCI, EARFCN, "dBm"), otherwise +CSQ's RSSI. The library reads the
 * fields after the RAT as magnitudes in dBm and dB (it negates them). Writes the RAT and fields, sets *level (the
 * main magnitude); -1 without service. */
static int Signal(char *out, size_t size, char *rat, int *level)
{
    const char *cops = FindLine("+COPS:");
    const char *rsrpLine = FindLine("$QCRSRP:");
    const char *rsrqLine = FindLine("$QCRSRQ:");
    const char *csq = FindLine("+CSQ:");
    int n, act = -1, rssi = 99, ber = 99;
    float rsrp, rsrq = -10;
    char oper[64];
    if (cops == NULL || sscanf(cops, "+COPS: %d,%d,\"%63[^\"]\",%d", &n, &n, oper, &act) != 4)
        act = -1;
    if (csq != NULL)
        sscanf(csq, "+CSQ: %d,%d", &rssi, &ber);
    int rssiDb = rssi < 32 ? 113 - 2 * rssi : -1;
    ber = ber == 99 ? 0 : ber;
    if ((act == 7 || act == 9 || act == 10 || act == 13 || act == 11 || act == 12) && rsrpLine != NULL &&
        sscanf(rsrpLine, "$QCRSRP: %*d,%*d,\"%f\"", &rsrp) == 1) {
        if (rsrqLine != NULL)
            sscanf(rsrqLine, "$QCRSRQ: %*d,%*d,\"%f\"", &rsrq);
        *level = (int)(-rsrp + 0.5f);
        strcpy(rat, "LTE");
        snprintf(out, size, "\"LTE\",%d,%d,%d,0", rssiDb >= 0 ? rssiDb : *level - 29, (int)(-rsrq + 0.5f), *level);
    } else if ((act == 2 || act == 4 || act == 5 || act == 6) && rssiDb >= 0) {
        *level = rssiDb;
        strcpy(rat, "WCDMA");
        snprintf(out, size, "\"WCDMA\",%d,10,%d,%d", rssiDb, rssiDb, ber);
    } else if (act >= 0 && rssiDb >= 0) {
        *level = rssiDb;
        strcpy(rat, "GSM");
        snprintf(out, size, "\"GSM\",%d,%d", rssiDb, ber);
    } else {
        *level = -1;
        strcpy(rat, "");
        return -1;
    }
    return 0;
}

/* ^HCSQ's answer: ^HCSQ: <n>,<n>,"<rat>",... (its report has no leading numbers). */
static void BuildHcsq(void)
{
    char body[128], rat[16], reply[160];
    int level;
    if (Signal(body, sizeof(body), rat, &level) == 0)
        snprintf(reply, sizeof(reply), "^HCSQ: 0,0,%s", body);
    else
        snprintf(reply, sizeof(reply), "^HCSQ: \"NOSERVICE\"");
    ToClient(reply);
    ToClient("OK");
}

/* The voice calls in +CLCC: <id>,<dir>,<stat>,<mode>,... The modem lists its LTE data bearers there too (mode 1):
 * left in, telephony takes them for calls. */
static int IsVoiceCall(const char *line, int *id, int *stat)
{
    int dir, mode;
    return sscanf(line, "+CLCC: %d,%d,%d,%d", id, &dir, stat, &mode) == 4 && mode == 0;
}

/* A call's <stat> from the last watch round's list, or -1. */
static int CallStat(int want)
{
    int id, stat, n;
    for (const char *p = g_lastCalls; sscanf(p, "%d,%d;%n", &id, &stat, &n) == 2; p += n) {
        if (id == want)
            return stat;
    }
    return -1;
}

/* How many voice calls the last watch round listed. */
static int CallCount(void)
{
    int id, stat, n, count = 0;
    for (const char *p = g_lastCalls; sscanf(p, "%d,%d;%n", &id, &stat, &n) == 2; p += n)
        count++;
    return count;
}

/* The modem's +CLCC can fail while a call is disconnecting and another stays up (2026-12-17, a conference: the data
 * bearer's line, then +CME ERROR: 100): that is no answer, not an empty list. Telephony took the empty list for "all
 * calls ended" and the remaining call for a new one. The last good voice lines stand in for a failed answer, and the
 * watch asks again shortly. */
#define CLCC_CACHE 8
static char g_clccCache[CLCC_CACHE][128];
static int g_clccCached, g_clccFailed;

static void BuildClcc(void)
{
    int id, stat;
    if (g_clccFailed) {
        Log("call: the modem's +CLCC failed; the last good list (%d) answers", g_clccCached);
        for (int i = 0; i < g_clccCached; i++)
            ToClient(g_clccCache[i]);
        ToClient("OK");
        return;
    }
    g_clccCached = 0;
    for (int i = 0; i < g_lineCount; i++) {
        if (IsVoiceCall(g_lines[i], &id, &stat)) {
            ToClient(g_lines[i]);
            if (g_clccCached < CLCC_CACHE)
                snprintf(g_clccCache[g_clccCached++], sizeof(g_clccCache[0]), "%s", g_lines[i]);
        }
    }
    ToClient("OK");
}

/* ^CCALLSTATE: <id>,<state>,<voice domain 0 = CS> for each call that changed, or for the last one when all ended
 * (the library only takes it as a cue). */
static void WatchCalls(void)
{
    char calls[128] = "", item[16], line[64];
    int id, stat, audio = 0, n;
    /* A failed list with calls known: kept, asked again soon (300 ms, 1 s after three failures in a row). With none
     * known it says nothing new (with the radio off every +CLCC fails: no fast retries there, 2026-12-17). */
    static int failures;
    if (g_clccFailed && g_lastCalls[0] == '\0')
        return;
    if (g_clccFailed) {
        long long retry = ++failures > 3 ? CALL_WATCH_MS : 300;
        Log("watch: the modem's +CLCC failed; calls kept as \"%s\", asked again in %lld ms", g_lastCalls, retry);
        if (g_nextWatch > NowMs() + retry)
            g_nextWatch = NowMs() + retry;
        return;
    }
    failures = 0;
    for (int i = 0; i < g_lineCount; i++) {
        if (IsVoiceCall(g_lines[i], &id, &stat) && strlen(calls) < sizeof(calls) - sizeof(item)) {
            snprintf(item, sizeof(item), "%d,%d;", id, stat);
            strcat(calls, item);
            if (strstr(g_lastCalls, item) == NULL) {
                snprintf(line, sizeof(line), "^CCALLSTATE: %d,%d,0", id, stat);
                ToClient(line);
            }
            /* Active, held, dialing or alerting: an incoming call gets audio once answered, as on Android. */
            audio |= stat <= 3;
        }
    }
    /* Each call that left the list ended (not only the last one when all are gone: in a conference the one that
     * hung up was never reported, 2026-12-17). */
    for (const char *p = g_lastCalls; sscanf(p, "%d,%d;%n", &id, &stat, &n) == 2; p += n) {
        char key[16];
        int gone = 1;
        snprintf(key, sizeof(key), "%d,", id);
        for (const char *q = calls; *q; q = strchr(q, ';') + 1) {
            if (!strncmp(q, key, strlen(key)))
                gone = 0;
            if (strchr(q, ';') == NULL)
                break;
        }
        if (gone) {
            snprintf(line, sizeof(line), "^CCALLSTATE: %d,6,0", id);
            ToClient(line);
        }
    }
    if (strcmp(calls, g_lastCalls))
        Log("watch: calls \"%s\"", calls);
    snprintf(g_lastCalls, sizeof(g_lastCalls), "%s", calls);
    CallAudio(audio);
    /* Every second while a call exists (the round was scheduled before it knew). */
    if (calls[0] != '\0' && g_nextWatch > NowMs() + CALL_WATCH_MS)
        g_nextWatch = NowMs() + CALL_WATCH_MS;
}

static void BuildNothing(void)
{
}

/* STATE_PATH, key=value lines (raw= the watch's answer lines, data= each call that is up: cid, APN, ^DHCP answer). */
static void WriteState(int sim)
{
    /* Written only when it changed (a round without news leaves the file alone). Built in a plain buffer:
     * open_memstream in the OHOS static libc returns -9 from fclose and an empty buffer (2026-12-17). */
    static char text[8192], last[8192];
    static int lastLen = -1;
    int n = snprintf(text, sizeof(text), "sim=%d\nimsi=%s\niccid=%s\nimei=%s\nname=%s\ncs=%s\nps=%s\n", sim, g_imsi,
        g_iccid, g_imeiValue, g_opLong, g_lastCs, g_lastPs);
    for (int i = 0; i < g_lineCount && n < (int)sizeof(text); i++)
        if (g_lines[i][0] == '+' || g_lines[i][0] == '$')
            n += snprintf(text + n, sizeof(text) - n, "raw=%s\n", g_lines[i]);
    for (int i = 0; i < DATA_CALLS && n < (int)sizeof(text); i++)
        if (g_calls[i].pid > 0 && g_calls[i].up)
            n += snprintf(text + n, sizeof(text) - n, "data=%d,%s,%s\n", g_calls[i].cid, g_ctxApn[g_calls[i].cid],
                g_calls[i].dhcp);
    if (n < 0 || n >= (int)sizeof(text) || (n == lastLen && !memcmp(text, last, n)))
        return;
    char tmp[sizeof(STATE_PATH) + 4];
    snprintf(tmp, sizeof(tmp), "%s.new", STATE_PATH);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0)
        return;
    ssize_t w = write(fd, text, n);
    if (close(fd) == 0 && w == n && rename(tmp, STATE_PATH) == 0) {
        memcpy(last, text, n);
        lastLen = n;
    }
}

static void BuildWatch(void)
{
    const char *cpin = FindLine("+CPIN:");
    int sim = cpin != NULL && strstr(cpin, "READY") != NULL;
    char line[160], body[128], rat[16];
    struct Reg r;
    int level;
    if (sim != g_lastSim) {
        Log("watch: SIM %s", sim ? "ready" : "not ready");
        g_reapply = sim && g_libraryUp;
        g_lastSim = sim;
        if (sim)
            WmsList(); /* the modem refuses the list before the SIM is ready */
        ToClient("^SIMST: 1");
    }
    ParseReg(FindLine("+CREG:"), &r);
    FormatReg(line, sizeof(line), "+CREG:", &r, 0);
    if (strcmp(line, g_lastCs)) {
        snprintf(g_lastCs, sizeof(g_lastCs), "%s", line);
        ToClient(line);
    }
    PsReg(&r);
    FormatReg(line, sizeof(line), "+CGREG:", &r, 0);
    if (strcmp(line, g_lastPs)) {
        snprintf(g_lastPs, sizeof(g_lastPs), "%s", line);
        ToClient(line);
    }
    /* Signal: on a change of RAT or of 3 dB or more (RSRP moves by fractions every few seconds). */
    if (Signal(body, sizeof(body), rat, &level) == 0 &&
        (strcmp(rat, g_lastRat) || g_lastLevel < 0 || abs(level - g_lastLevel) >= 3)) {
        snprintf(g_lastRat, sizeof(g_lastRat), "%s", rat);
        g_lastLevel = level;
        snprintf(line, sizeof(line), "^HCSQ: %s", body);
        ToClient(line);
    } else if (level < 0) {
        g_lastRat[0] = '\0';
        g_lastLevel = -1;
    }
    WatchCalls();
    /* +CPMS: "SM",n,m,"SM",n,m,"ME",used,total: the third is where the modem keeps incoming messages. */
    const char *cpms = FindLine("+CPMS:");
    int used = 0;
    if (cpms != NULL && sscanf(cpms, "+CPMS: \"%*[^\"]\",%*d,%*d,\"%*[^\"]\",%*d,%*d,\"%*[^\"]\",%d", &used) == 1) {
        /* Only messages WMS hasn't reported are the poll's business. */
        g_smsWaiting = used > g_wmsKnownCount ? used : 0;
        if (used == 0)
            g_pollSeenCount = 0;
    }
    WriteState(sim);
}

/* The first stored message that WMS hasn't reported within SMS_POLL_GRACE_MS, to the library as an incoming one. */
static void BuildSmsFetch(void)
{
    int index, stat, len, listed = 0;
    char line[64];
    long long now = NowMs();
    for (int i = 0; i + 1 < g_lineCount; i++) {
        if (sscanf(g_lines[i], "+CMGL: %d,%d,%*[^,],%d", &index, &stat, &len) != 3 &&
            sscanf(g_lines[i], "+CMGL: %d,%d,,%d", &index, &stat, &len) != 3)
            continue;
        if (!strncmp(g_lines[i + 1], "+CMGL:", 6))
            continue;
        listed++;
        if (IndexIn(g_wmsKnown, g_wmsKnownCount, index) >= 0 ||
            (g_wmsUp && PollSeenFor(index, now) < SMS_POLL_GRACE_MS))
            continue;
        PollSeenForget(index);
        g_smsFromWms = 0;
        Log("sms: message %d to the library (poll: WMS did not report it)", index);
        snprintf(line, sizeof(line), "+CMT: ,%d", len);
        ToClientSms(line, g_lines[i + 1]);
        g_smsIndex = index;
        g_smsDeadline = NowMs() + SMS_ACK_MS;
        return;
    }
    if (listed == 0)
        Log("sms: %d waiting but none listed", g_smsWaiting);
    g_smsWaiting = 0;
}

/* The +COPS? answers in order, or "no operator" when the modem had none (no subscription). */
static void BuildCops(void)
{
    int n = 0;
    for (int i = 0; i < g_lineCount; i++) {
        if (!strncmp(g_lines[i], "+COPS:", 6)) {
            ToClient(g_lines[i]);
            n++;
        }
    }
    if (n == 0)
        ToClient("+COPS: 0");
    ToClient("OK");
}

static void StartInternal(int port, void (*build)(void), int count, ...)
{
    va_list ap;
    va_start(ap, count);
    for (int i = 0; i < count; i++)
        g_queries[i] = va_arg(ap, const char *);
    va_end(ap);
    g_queryCount = count;
    g_queryIndex = 0;
    g_lineCount = 0;
    g_build = build;
    g_state = INTERNAL;
    g_port = port;
    g_deadline = NowMs() + CMD_TIMEOUT_MS;
    ToModem(port, g_queries[0]);
}

static void DataInit(void)
{
    for (int i = 0; i < DATA_CALLS; i++)
        g_calls[i] = (struct DataCall){ .cid = -1, .pid = -1, .fd = -1 };
}

static struct DataCall *DataFind(int cid)
{
    for (int i = 0; i < DATA_CALLS; i++)
        if (g_calls[i].pid > 0 && g_calls[i].cid == cid)
            return &g_calls[i];
    return NULL;
}

/* A call's tool has exited (or been told to): reap it. */
static int DataReap(struct DataCall *c)
{
    int status = 0;
    if (c->fd >= 0)
        close(c->fd);
    if (c->pid > 0)
        waitpid(c->pid, &status, 0);
    Log("data: call on context %d ended (%s %d)", c->cid, WIFSIGNALED(status) ? "signal" : "exit",
        WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status));
    if (g_dataPending == c - g_calls)
        g_dataPending = -1;
    *c = (struct DataCall){ .cid = -1, .pid = -1, .fd = -1 };
    return status;
}

/* Ends a call: asteroids_data stops the network on SIGTERM, within a few seconds. */
static void DataStop(struct DataCall *c)
{
    if (c->pid <= 0)
        return;
    c->up = 0;
    kill(c->pid, SIGTERM);
    for (long long until = NowMs() + 5000; NowMs() < until;) {
        struct pollfd pfd = { c->fd, POLLIN, 0 };
        char buf[256];
        if (poll(&pfd, 1, 200) > 0 && read(c->fd, buf, sizeof(buf)) == 0)
            break;
    }
    if (waitpid(c->pid, NULL, WNOHANG) == 0) {
        kill(c->pid, SIGKILL);
        Log("data: asteroids_data killed");
    }
    DataReap(c);
}

/* A call a previous run of the proxy started: the library starts over, so it goes. */
static void DataKillStale(void)
{
    DIR *d = opendir("/proc");
    struct dirent *e;
    while (d != NULL && (e = readdir(d)) != NULL) {
        char path[64], comm[32] = "";
        if (!isdigit((unsigned char)e->d_name[0]))
            continue;
        snprintf(path, sizeof(path), "/proc/%s/comm", e->d_name);
        FILE *f = fopen(path, "r");
        if (f == NULL)
            continue;
        if (fgets(comm, sizeof(comm), f) != NULL && !strcmp(comm, "asteroids_data\n")) {
            Log("data: ending a previous run's call (pid %s)", e->d_name);
            kill(atoi(e->d_name), SIGTERM);
        }
        fclose(f);
    }
    if (d != NULL)
        closedir(d);
}

/* Starts a call on the context in a free call slot; returns the slot or -1. 27.007's PDP types to IP families. */
static int DataStart(int cid)
{
    int fds[2], slot;
    const char *type = g_ctxType[cid];
    const char *family = !strcasecmp(type, "IPV6") ? "6" : !strcasecmp(type, "IPV4V6") ? "46" : "4";
    char mux[4], auth[4];
    for (slot = 0; slot < DATA_CALLS && g_calls[slot].pid > 0; slot++)
        ;
    if (slot == DATA_CALLS || pipe2(fds, O_CLOEXEC) < 0)
        return -1;
    snprintf(mux, sizeof(mux), "%d", slot + 1);
    snprintf(auth, sizeof(auth), "%d", g_ctxAuth[cid]);
    pid_t pid = fork();
    if (pid == 0) {
        int log = open(DATA_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
        dup2(fds[1], 1);
        if (log >= 0)
            dup2(log, 2);
        for (int fd = 3; fd < 256; fd++)
            close(fd);
        execl(DATA_TOOL, "asteroids_data", g_ctxApn[cid], family, mux, auth, g_ctxUser[cid], g_ctxPassword[cid],
            (char *)NULL);
        _exit(127);
    }
    close(fds[1]);
    if (pid < 0) {
        close(fds[0]);
        return -1;
    }
    fcntl(fds[0], F_SETFL, fcntl(fds[0], F_GETFL) | O_NONBLOCK);
    g_calls[slot] = (struct DataCall){ .cid = cid, .pid = pid, .fd = fds[0] };
    Log("data: starting a call on context %d (%s, IPv%s, rmnet_data%d)", cid, g_ctxApn[cid], family, slot);
    return slot;
}

static unsigned int Ipv4(const char *s)
{
    struct in_addr a = { 0 };
    inet_pton(AF_INET, s, &a);
    return a.s_addr;
}

/* asteroids_data's settings, once all are out (MTU= is the last): Huawei's ^DHCP line, IPv4 addresses as the library
 * reads them (hex of the address's bytes in memory order, 0 without IPv4), then the interface, MTU and IPv6 settings
 * (see patch-ril-vendor.py's data_link_info), and the call is up. */
static void DataSettings(struct DataCall *c)
{
    char iface[16] = "", addr[64] = "", gw[64] = "", dns1[64] = "", dns2[64] = "", addr6[64] = "", gw6[64] = "",
        dns6_1[64] = "", dns6_2[64] = "";
    int prefix = 0, prefix6 = 0, mtu = 0, done = 0;
    struct { const char *key; char *value; } keys[] = { { "IFACE=", iface }, { "ADDR=", addr }, { "GW=", gw },
        { "DNS1=", dns1 }, { "DNS2=", dns2 }, { "ADDR6=", addr6 }, { "GW6=", gw6 }, { "DNS6_1=", dns6_1 },
        { "DNS6_2=", dns6_2 } };
    c->out[c->outLen] = '\0';
    for (char *line = strtok(c->out, "\n"); line != NULL; line = strtok(NULL, "\n")) {
        for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++)
            if (!strncmp(line, keys[k].key, strlen(keys[k].key)))
                snprintf(keys[k].value, k == 0 ? sizeof(iface) : 64, "%s", line + strlen(keys[k].key));
        if (!strncmp(line, "PREFIX=", 7))
            prefix = atoi(line + 7);
        else if (!strncmp(line, "PREFIX6=", 8))
            prefix6 = atoi(line + 8);
        else if (!strncmp(line, "MTU=", 4)) {
            mtu = atoi(line + 4);
            done = 1;
        }
    }
    c->outLen = 0;
    if (!done)
        return;
    unsigned int mask = htonl(addr[0] && prefix > 0 && prefix <= 32 ? 0xffffffffu << (32 - prefix) : 0);
    char v6[80] = "";
    if (addr6[0])
        snprintf(v6, sizeof(v6), "%s/%d", addr6, prefix6);
    snprintf(c->dhcp, sizeof(c->dhcp), "^DHCP: %x,%x,%x,%x,%x,%x,150000000,50000000,\"%s\",%d,\"%s\",\"%s\",\"%s\","
        "\"%s\"", Ipv4(addr), mask, Ipv4(gw), Ipv4(gw), Ipv4(dns1), Ipv4(dns2), iface, mtu, v6, gw6, dns6_1, dns6_2);
    c->up = 1;
    Log("data: up on context %d (%s): %s/%d via %s, DNS %s %s; %s via %s, DNS %s %s; MTU %d", c->cid, iface, addr,
        prefix, gw, dns1, dns2, v6[0] ? v6 : "no IPv6", gw6, dns6_1, dns6_2, mtu);
    if (g_state == DATA && g_dataPending == c - g_calls) {
        g_dataPending = -1;
        ToClient("OK");
        Finish();
    }
}

/* Output from a call's asteroids_data, or its end. */
static void DataInput(struct DataCall *c)
{
    char buf[512];
    ssize_t r = read(c->fd, buf, sizeof(buf));
    if (r < 0 && (errno == EAGAIN || errno == EINTR))
        return;
    if (r > 0) {
        if (c->outLen + (size_t)r >= sizeof(c->out))
            c->outLen = 0;
        memcpy(c->out + c->outLen, buf, (size_t)r);
        c->outLen += (size_t)r;
        c->out[c->outLen] = '\0';
        if (!c->up && strstr(c->out, "MTU=") != NULL && c->out[c->outLen - 1] == '\n')
            DataSettings(c);
        return;
    }
    int wasUp = c->up, pending = g_state == DATA && g_dataPending == c - g_calls;
    DataReap(c);
    if (pending) {
        ToClient("ERROR");
        Finish();
    } else if (wasUp) {
        ToClient("^DATADISCONN");
    }
}

static void DataCommand(const char *cmd, const char *up)
{
    char line[600];
    int cid, on;
    struct DataCall *c;
    if (!strncmp(up, "AT+CGDCONT=", 11)) {
        /* <cid>[,"<type>","<apn>",...]; a cid alone clears it. */
        char type[16] = "", apn[100] = "";
        int n = sscanf(cmd + 11, "%d,\"%15[^\"]\",\"%99[^\"]\"", &cid, type, apn);
        if (n < 1 || cid < 1 || cid > DATA_CIDS) {
            ToClient("ERROR");
            return;
        }
        snprintf(g_ctxType[cid], sizeof(g_ctxType[cid]), "%s", n >= 2 ? type : "");
        snprintf(g_ctxApn[cid], sizeof(g_ctxApn[cid]), "%s", n >= 3 ? apn : "");
        g_ctxAuth[cid] = 0;
        g_ctxUser[cid][0] = g_ctxPassword[cid][0] = '\0';
        ToClient("OK");
    } else if (!strcmp(up, "AT+CGDCONT?")) {
        for (cid = 1; cid <= DATA_CIDS; cid++) {
            if (g_ctxType[cid][0] == '\0')
                continue;
            snprintf(line, sizeof(line), "+CGDCONT: %d,\"%s\",\"%s\",\"\",0,0", cid, g_ctxType[cid], g_ctxApn[cid]);
            ToClient(line);
        }
        ToClient("OK");
    } else if (!strcmp(up, "AT+CGACT?")) {
        for (cid = 1; cid <= DATA_CIDS; cid++) {
            if (g_ctxType[cid][0] == '\0')
                continue;
            c = DataFind(cid);
            snprintf(line, sizeof(line), "+CGACT: %d,%d", cid, c != NULL && c->up);
            ToClient(line);
        }
        ToClient("OK");
    } else if (sscanf(up, "AT^DHCP=%d", &cid) == 1 || !strcmp(up, "AT^DHCP?")) {
        /* AT^DHCP? (the unpatched library's form): the first call that is up. */
        c = NULL;
        for (int i = 0; i < DATA_CALLS && c == NULL; i++)
            if (g_calls[i].up && (up[7] == '?' || g_calls[i].cid == cid))
                c = &g_calls[i];
        if (c != NULL)
            ToClient(c->dhcp);
        ToClient(c != NULL ? "OK" : "ERROR");
    } else if (!strncmp(up, "AT^AUTHDATA=", 12)) {
        /* <cid>,<auth>,"","<password>","<user>": case kept, from the command as sent. Auth 0 none, 1 PAP, 2 CHAP,
         * 3 either (QMI's preference bits). */
        char password[64] = "", user[64] = "";
        int auth = 0;
        if (sscanf(cmd + 12, "%d,%d,\"\",\"%63[^\"]\",\"%63[^\"]\"", &cid, &auth, password, user) >= 2 && cid >= 1 &&
            cid <= DATA_CIDS) {
            g_ctxAuth[cid] = auth >= 0 && auth <= 3 && user[0] ? auth : 0;
            snprintf(g_ctxUser[cid], sizeof(g_ctxUser[cid]), "%s", user);
            snprintf(g_ctxPassword[cid], sizeof(g_ctxPassword[cid]), "%s", password);
        }
        ToClient("OK");
    } else if (sscanf(up + 11, "%d,%d", &cid, &on) == 2) { /* AT^NDISDUP=<cid>,<on> */
        if (!on) {
            for (int i = 0; i < DATA_CALLS; i++)
                if (g_calls[i].pid > 0 && (g_calls[i].cid == cid || cid < 0)) {
                    Log("data: the library ends the call on context %d", g_calls[i].cid);
                    DataStop(&g_calls[i]);
                }
            ToClient("OK");
        } else if ((c = DataFind(cid)) != NULL) {
            ToClient(c->up ? "OK" : "ERROR");
        } else if (cid < 1 || cid > DATA_CIDS || g_ctxType[cid][0] == '\0' || (g_dataPending = DataStart(cid)) < 0) {
            ToClient("ERROR");
        } else {
            g_state = DATA;
            g_port = 0;
            g_deadline = NowMs() + DATA_SETUP_MS;
        }
    } else {
        ToClient("ERROR");
    }
}

/* A command from the library: answered here, or passed to its slot's port. */
static void HandleCommand(const char *line)
{
    char up[512];
    size_t i;
    int port = 0;
    const char *cmd = line;
    if (!strncmp(cmd, SLOT_TAG, strlen(SLOT_TAG))) {
        port = 1;
        cmd += strlen(SLOT_TAG);
    }
    for (i = 0; cmd[i] != '\0' && i < sizeof(up) - 1; i++)
        up[i] = (char)toupper((unsigned char)cmd[i]);
    up[i] = '\0';
    Log(">%d> %s", port + 1, cmd);
    if (port == 0 && !strncmp(up, "AT+CFUN=", 8))
        snprintf(g_cfun, sizeof(g_cfun), "%s", up);
    /* The library's first command after it opens the pty: it missed any earlier reports, so the watch sends them all
     * again on its next round. */
    if (!strncmp(up, "ATE0", 4)) {
        g_libraryUp = 1;
        g_lastSim = g_lastLevel = -1;
        g_lastCs[0] = g_lastPs[0] = g_lastRat[0] = g_lastCalls[0] = '\0';
        g_nextWatch = 0;
    }
    /* Telephony's notification filter (see g_filter): the proxy's own, not the modem's. */
    if (port == 0 && !strncmp(up, "AT^ASTFILTER=", 13)) {
        int was = WatchWanted();
        g_filter = atoi(up + 13);
        Log("filter: %d (signal %s, network %s)", g_filter, g_filter & FILTER_SIGNAL ? "on" : "off",
            g_filter & FILTER_NETWORK ? "on" : "off");
        if (WatchWanted() != was)
            NasIndications(WatchWanted());
        if (WatchWanted() && !was)
            g_nextWatch = 0; /* the library hears what changed meanwhile */
        else if (!WatchWanted() && g_lastCalls[0] == '\0')
            g_nextWatch = NEVER;
        ToClient("OK");
        return;
    }
    /* Call control: the watch looks at the call list right after it. */
    if (up[0] == 'A' && up[1] == 'T' && (up[2] == 'D' || up[2] == 'A' || up[2] == 'H' || !strncmp(up, "AT+CHLD", 7) ||
        !strncmp(up, "AT+CHUP", 7)))
        g_nextWatch = 0;

    /* The library's acknowledgement of an incoming message: for one the proxy handed over from storage, the modem has
     * nothing pending; the stored copy goes once telephony has kept it. */
    if (port == 0 && !strncmp(up, "AT+CNMA", 7) && g_smsIndex >= 0) {
        int ok = !strcmp(up, "AT+CNMA") || !strcmp(up, "AT+CNMA=1") || !strcmp(up, "AT+CNMA=0");
        Log("sms: message %d %s", g_smsIndex, ok ? "kept by telephony" : "refused by telephony");
        if (ok && g_smsFromWms)
            WmsDelete(g_smsIndex);
        else if (ok)
            g_smsDelete = g_smsIndex;
        else if (g_smsFromWms)
            IndexDel(g_wmsKnown, &g_wmsKnownCount, g_smsIndex); /* stays stored: the poll's, as before */
        g_smsIndex = -1;
        ToClient("OK");
        return;
    }
    /* Huawei report and mode settings: nothing to set on this modem. */
    if (!strncmp(up, "AT^HCSQ=", 8) || !strncmp(up, "AT^CURCEX=", 10) || !strncmp(up, "AT^SIMST=", 9) ||
        !strncmp(up, "AT^TIME=", 8)) {
        ToClient("OK");
        return;
    }
    if (!strncmp(up, "AT+CGDCONT", 10) || !strcmp(up, "AT+CGACT?") || !strncmp(up, "AT^NDISDUP=", 11) ||
        !strncmp(up, "AT^DHCP", 7) || !strncmp(up, "AT^AUTHDATA=", 12)) {
        if (port == 0)
            DataCommand(cmd, up);
        else
            ToClient("ERROR");
        return;
    }
    if (!strcmp(up, "AT^MONSC")) {
        ToClient("^MONSC: NONE");
        ToClient("OK");
        return;
    }
    if (!strcmp(up, "AT^MONNC")) {
        ToClient("^MONNC: NONE");
        ToClient("OK");
        return;
    }
    if (g_ports[port].fd < 0) {
        ToClient("ERROR");
        return;
    }
    /* A port not yet on its subscription would answer for the other slot. */
    if (!g_ports[port].bound) {
        g_ports[port].bound = PortCommand(g_ports[port].fd, g_ports[port].bind) == 0;
        Log("slot %d: %s %s", port + 1, g_ports[port].bind, g_ports[port].bound ? "ok" : "failed");
        if (!g_ports[port].bound) {
            ToClient("ERROR");
            return;
        }
    }
    if (!strcmp(up, "AT^HCSQ?")) {
        StartInternal(port, BuildHcsq, 4, "AT+COPS?", "AT$QCRSRP?", "AT$QCRSRQ?", "AT+CSQ");
        return;
    }
    /* The operator in its three formats; split up, as with no subscription the modem's answer to the compound
     * command trails past its ERROR and runs into the next command. */
    if (!strcmp(up, "AT+COPS=3,0;+COPS?;+COPS=3,1;+COPS?;+COPS=3,2;+COPS?")) {
        StartInternal(port, BuildCops, 6, "AT+COPS=3,0", "AT+COPS?", "AT+COPS=3,1", "AT+COPS?", "AT+COPS=3,2",
            "AT+COPS?");
        return;
    }
    if (!strcmp(up, "AT+CLCC")) {
        StartInternal(port, BuildClcc, 1, "AT+CLCC");
        return;
    }
    /* ATH ends data calls on this modem's AT processor; +CHUP ends voice calls. */
    if (!strcmp(up, "ATH"))
        cmd = "AT+CHUP";
    /* Declining: the library releases a ringing call like any other (AT+CHLD=1<id>), which this modem refuses for a
     * call not yet answered (+CME ERROR: 257) and the caller kept hearing it ring. An incoming call (stat 4) is
     * rejected with +CHUP, a waiting one (stat 5, another call active) with +CHLD=0 (user busy). The same refusal
     * hit an outgoing call cancelled before the far end answered (dialing 2, alerting 3; 2026-12-17: the other phone
     * kept ringing): +CHUP too, when it is the only call (+CHUP ends them all). */
    int chldId;
    char chldEnd;
    if (port == 0 && !strncmp(up, "AT+CHLD=1", 9) && sscanf(up + 9, "%d%c", &chldId, &chldEnd) == 1) {
        int stat = CallStat(chldId);
        if (stat == 4 || stat == 5 || ((stat == 2 || stat == 3) && CallCount() == 1)) {
            cmd = stat == 5 ? "AT+CHLD=0" : "AT+CHUP";
            Log("call: %s ends call %d (stat %d, not connected) as %s", up, chldId, stat, cmd);
        }
    }
    /* Incoming SMS stored, not routed (mt 2 -> 1): see g_smsWaiting. */
    static char cnmi[64];
    if (port == 0 && !strncmp(up, "AT+CNMI=", 8) && isdigit((unsigned char)up[8]) && up[9] == ',' && up[10] == '2' &&
        strlen(up) < sizeof(cnmi)) {
        snprintf(cnmi, sizeof(cnmi), "%s", up);
        cnmi[10] = '1';
        Log("sms: the library's +CNMI as %s (stored, not routed)", cnmi);
        cmd = cnmi;
    }
    if (!strcmp(up, "AT^SYSINFOEX")) {
        StartInternal(port, BuildSysinfoex, 5, "AT+CPIN?", "AT+CREG?", "AT+CGREG?", "AT+CEREG?", "AT+COPS?");
        return;
    }
    /* Registration in the form the library parses (see FormatReg); packet registration includes LTE's. */
    if (!strcmp(up, "AT+CREG?")) {
        StartInternal(port, BuildCreg, 1, "AT+CREG?");
        return;
    }
    if (!strcmp(up, "AT+CGREG?")) {
        StartInternal(port, BuildCgreg, 3, "AT+CGREG?", "AT+CEREG?", "AT+CREG?");
        return;
    }
    g_fallback = NULL;
    if (!strcmp(up, "AT+CEREG?"))
        g_fallback = "+CEREG: 2,0";
    else if (!strcmp(up, "AT+COPS?"))
        g_fallback = "+COPS: 0";
    g_imei = !strcmp(up, "AT+CGSN");
    g_cpin = port == 0 && !strcmp(up, "AT+CPIN?");
    g_wantImsi = port == 0 && !strcmp(up, "AT+CIMI");
    g_wantIccid = port == 0 && !strncmp(up, "AT+CRSM=176,12258,", 18);
    g_cgmr = !strcmp(up, "AT+CGMR");
    g_state = CLIENT;
    g_port = port;
    g_deadline = NowMs() + CMD_TIMEOUT_MS;
    ToModem(port, cmd);
}

static int IsImei(const char *line)
{
    size_t n = strlen(line);
    for (size_t i = 0; i < n; i++) {
        if (!isdigit((unsigned char)line[i]))
            return 0;
    }
    return n >= 14 && n <= 17;
}

static void NextCommand(void)
{
    while (g_state == IDLE && g_queueHead != g_queueTail) {
        char cmd[512];
        memcpy(cmd, g_queue[g_queueHead], sizeof(cmd));
        g_queueHead = (g_queueHead + 1) % 16;
        HandleCommand(cmd);
    }
}

static void Finish(void)
{
    g_state = IDLE;
    g_watch = 0;
    NextCommand();
}

/* A line that answers query: "AT+COPS=3,0" and "AT+COPS?" are both answered by "+COPS: ...". */
static int Answers(const char *query, const char *line)
{
    size_t n = strcspn(query + 2, "?=;");
    return !strncmp(line, query + 2, n) && line[n] == ':';
}

static void Unsolicited(int port, const char *line)
{
    /* The library has one channel and takes every report for slot 1's. */
    if (port == 0) {
        if (!strcmp(line, "OK") && NowMs() < g_swallowOkUntil) {
            Log("<-1 OK (late, for +CGSN)");
            return;
        }
        /* The modem's registration reports carry 27.007's AcT numbers, which the library reads as its own: the watch
         * reports registration instead. */
        if (!strncmp(line, "+CREG:", 6) || !strncmp(line, "+CGREG:", 7) || !strncmp(line, "+CEREG:", 7)) {
            Log("<-1 %s (the watch reports it)", line);
            return;
        }
        /* A call arriving or ending: the watch looks at the call list at once. */
        if (!strcmp(line, "RING") || !strncmp(line, "+CRING:", 7) || !strcmp(line, "NO CARRIER") ||
            !strncmp(line, "+CLIP:", 6) || !strncmp(line, "+CCWA:", 6))
            g_nextWatch = 0;
        /* Qualcomm's SIM state report, for Huawei's: the library then asks +CPIN? again. */
        if (!strncmp(line, "$QCSIMSTAT:", 11)) {
            Log("<-1 %s", line);
            ToClient("^SIMST: 1");
            return;
        }
        ToClient(line);
    } else {
        Log("<-2 %s (slot 2 report, not passed on)", line);
    }
}

static void ModemLine(int port, const char *line)
{
    if (g_state == IDLE || g_state == DATA || port != g_port) {
        Unsolicited(port, line);
        return;
    }
    if (g_state == INTERNAL) {
        if (IsFinal(line)) {
            if (!g_watch)
                Log("<-%d %s", port + 1, line);
            if (!strcmp(g_queries[g_queryIndex], "AT+CLCC"))
                g_clccFailed = strcmp(line, "OK") != 0;
            if (++g_queryIndex < g_queryCount) {
                ToModem(port, g_queries[g_queryIndex]);
                return;
            }
            g_build();
            Finish();
            return;
        }
        /* +CMGL's PDU follows its header line, unprefixed. */
        if (g_lineCount > 0 && g_lineCount < MAX_LINES && !strncmp(g_lines[g_lineCount - 1], "+CMGL:", 6) &&
            line[0] != '+' && isxdigit((unsigned char)line[0])) {
            snprintf(g_lines[g_lineCount++], sizeof(g_lines[0]), "%s", line);
            return;
        }
        if (Answers(g_queries[g_queryIndex], line) && g_lineCount < MAX_LINES) {
            if (!g_watch)
                Log("<-%d %s", port + 1, line);
            snprintf(g_lines[g_lineCount++], sizeof(g_lines[0]), "%s", line);
            return;
        }
        Unsolicited(port, line);
        return;
    }
    if (g_fallback != NULL && !strcmp(line, "ERROR")) {
        Log("<-%d ERROR (no subscription)", port + 1);
        ToClient(g_fallback);
        ToClient("OK");
        Finish();
        return;
    }
    if (g_cgmr && line[0] != '+' && !IsFinal(line)) {
        char reply[300];
        snprintf(reply, sizeof(reply), "+CGMR: %.280s", line);
        ToClient(reply);
        /* No final result follows, as with +CGSN. */
        ToClient("OK");
        g_swallowOkUntil = NowMs() + 2000;
        Finish();
        return;
    }
    ToClient(line);
    if (port == 0) {
        char name[64];
        if (sscanf(line, "+COPS: %*d,0,\"%63[^\"]\"", name) == 1)
            snprintf(g_opLong, sizeof(g_opLong), "%s", name);
        if (g_wantImsi && strspn(line, "0123456789") == strlen(line) && strlen(line) >= 6)
            snprintf(g_imsi, sizeof(g_imsi), "%s", line);
        if (g_wantIccid && sscanf(line, "+CRSM: 144,0,\"%63[0-9A-Fa-f]\"", name) == 1)
            snprintf(g_iccid, sizeof(g_iccid), "%s", name);
    }
    if (g_cpin && (!strncmp(line, "+CPIN:", 6) || !strncmp(line, "+CME ERROR:", 11)))
        g_lastSim = strstr(line, "READY") != NULL;
    if (g_imei && IsImei(line)) {
        if (port == 0)
            snprintf(g_imeiValue, sizeof(g_imeiValue), "%s", line);
        ToClient("OK");
        g_swallowOkUntil = NowMs() + 2000;
        Finish();
        return;
    }
    if (IsFinal(line))
        Finish();
}

static void ClientInput(const char *data, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        char c = data[i];
        if (g_pduPort >= 0) {
            WriteAll(g_ports[g_pduPort].fd, &c, 1);
            if (c == 0x1a || c == 0x1b) {
                g_pduPort = -1;
                Log("-> <pdu>");
            }
            continue;
        }
        if (c == '\r' || c == '\n') {
            if (g_clientLen == 0)
                continue;
            g_clientBuf[g_clientLen] = '\0';
            g_clientLen = 0;
            if (g_state == IDLE) {
                HandleCommand(g_clientBuf);
            } else if ((g_queueTail + 1) % 16 != g_queueHead) {
                snprintf(g_queue[g_queueTail], sizeof(g_queue[0]), "%s", g_clientBuf);
                g_queueTail = (g_queueTail + 1) % 16;
            } else {
                Log("queue full, dropped %s", g_clientBuf);
            }
            continue;
        }
        if (g_clientLen < sizeof(g_clientBuf) - 1)
            g_clientBuf[g_clientLen++] = c;
    }
}

static void ModemInput(int port, const char *data, size_t n)
{
    struct Port *p = &g_ports[port];
    for (size_t i = 0; i < n; i++) {
        char c = data[i];
        if (c == '\r' || c == '\n') {
            if (p->len > 0) {
                p->buf[p->len] = '\0';
                p->len = 0;
                ModemLine(port, p->buf);
            }
            continue;
        }
        if (p->len < sizeof(p->buf) - 1)
            p->buf[p->len++] = c;
        /* The SMS PDU prompt has no line end. */
        if (p->len == 2 && p->buf[0] == '>' && p->buf[1] == ' ') {
            p->len = 0;
            Log("<< > ");
            WriteAll(g_pty, "> ", 2);
            g_pduPort = port;
        }
    }
}

/* Sends cmd and waits up to 2 s for its final result, before the port joins the main loop. */
static int PortCommand(int fd, const char *cmd)
{
    char buf[512];
    size_t len = 0;
    long long end = NowMs() + 2000;
    WriteAll(fd, cmd, strlen(cmd));
    WriteAll(fd, "\r", 1);
    while (NowMs() < end) {
        struct pollfd pfd = { fd, POLLIN, 0 };
        if (poll(&pfd, 1, 200) <= 0)
            continue;
        ssize_t r = read(fd, buf + len, sizeof(buf) - 1 - len);
        if (r <= 0)
            return -1;
        len += (size_t)r;
        buf[len] = '\0';
        if (strstr(buf, "OK\r") || strstr(buf, "OK\n"))
            return 0;
        if (strstr(buf, "ERROR"))
            return -1;
        if (len >= sizeof(buf) - 1)
            len = 0;
    }
    return -1;
}

static void OpenPort(int port)
{
    struct Port *p = &g_ports[port];
    p->fd = open(p->path, O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (p->fd < 0)
        return;
    p->len = 0;
    if (port == 0 && p->closed) {
        g_restoreCfun = g_cfun[0] != '\0';
        g_reapply = g_libraryUp;
    }
    PortCommand(p->fd, "ATE0");
    PortCommand(p->fd, "AT+CMEE=1"); /* numeric errors, as the library sets them (a restarted modem forgets) */
    p->bound = PortCommand(p->fd, p->bind) == 0;
    Log("slot %d: %s open, %s %s", port + 1, p->path, p->bind, p->bound ? "ok" : "failed (retried per command)");
    /* SIM state reports (the card becomes ready once asteroids_uim activates it, or is inserted or removed). */
    if (port == 0)
        Log("slot 1: SIM reports %s", PortCommand(p->fd, "AT$QCSIMSTAT=1") == 0 ? "on" : "failed");
}

static void ClosePort(int port, const char *why)
{
    Log("slot %d: %s closed: %s", port + 1, g_ports[port].path, why);
    close(g_ports[port].fd);
    g_ports[port].fd = -1;
    g_ports[port].bound = 0;
    g_ports[port].closed = 1;
    if (g_pduPort == port)
        g_pduPort = -1;
    if (g_state != IDLE && g_port == port) {
        if (!g_watch)
            ToClient("ERROR");
        Finish();
    }
}

static int MakePty(void)
{
    int fd = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (fd < 0 || grantpt(fd) < 0 || unlockpt(fd) < 0) {
        Log("pty: %s", strerror(errno));
        return -1;
    }
    char *name = ptsname(fd);
    if (name == NULL)
        return -1;
    /* The slave stays open here too, so the library closing and reopening it never gives us EIO; raw, as the
     * library sets only its default device raw. */
    int slave = open(name, O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (slave < 0)
        return -1;
    struct termios ios;
    tcgetattr(slave, &ios);
    cfmakeraw(&ios);
    tcsetattr(slave, TCSANOW, &ios);
    chown(name, RADIO_UID, RADIO_GID);
    chmod(name, 0660);
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%s.new", g_linkPath);
    unlink(tmp);
    if (symlink(name, tmp) < 0 || rename(tmp, g_linkPath) < 0) {
        Log("link %s: %s", g_linkPath, strerror(errno));
        return -1;
    }
    Log("%s -> %s", g_linkPath, name);
    return fd;
}

/* The modem's QMI services the proxy listens to: voice (VOICE_SERVICE) and messaging (WMS_SERVICE). The lookups
 * report each service whenever it (re)appears, after a modem restart too; the registrations go again then. */
static void QmiOpen(void)
{
    g_qrtr = qrtr_open(0);
    if (g_qrtr < 0 || qrtr_new_lookup(g_qrtr, VOICE_SERVICE, 0, 0) < 0 ||
        qrtr_new_lookup(g_qrtr, WMS_SERVICE, 0, 0) < 0 || qrtr_new_lookup(g_qrtr, NAS_SERVICE, 0, 0) < 0 ||
        qrtr_new_lookup(g_qrtr, UIM_SERVICE, 0, 0) < 0) {
        Log("qmi: no QRTR socket (%s); calls, SMS and network only through the watch", strerror(errno));
        if (g_qrtr >= 0)
            close(g_qrtr);
        g_qrtr = -1;
    }
}

/* A QMI message's TLV, or NULL. */
static const unsigned char *QmiTlv(const unsigned char *d, size_t n, int type, unsigned int *len)
{
    for (size_t off = 7; off + 3 <= n;) {
        unsigned int l = d[off + 1] | d[off + 2] << 8;
        if (off + 3 + l > n)
            break;
        if (d[off] == type) {
            *len = l;
            return d + off + 3;
        }
        off += 3 + l;
    }
    return NULL;
}

static int QmiOk(const unsigned char *d, size_t n)
{
    unsigned int l;
    const unsigned char *r = QmiTlv(d, n, 0x02, &l);
    return r != NULL && l >= 4 && r[0] == 0 && r[1] == 0;
}

static void QmiSend(unsigned int node, unsigned int port, unsigned int mid, const unsigned char *tlvs, unsigned int len)
{
    static unsigned short txn;
    unsigned char req[128];
    if (len > sizeof(req) - 7)
        return;
    txn++;
    req[0] = QMI_REQUEST;
    req[1] = txn & 0xff;
    req[2] = txn >> 8;
    req[3] = mid & 0xff;
    req[4] = mid >> 8;
    req[5] = len & 0xff;
    req[6] = len >> 8;
    memcpy(req + 7, tlvs, len);
    qrtr_sendto(g_qrtr, node, port, req, 7 + len);
}

static void WmsSend(unsigned int mid, const unsigned char *tlvs, unsigned int len)
{
    QmiSend(g_wmsNode, g_wmsPort, mid, tlvs, len);
}

/* NAS indications (serving system 0x13, system info 0x18, signal info 0x19, PLMN name 0x1E), on while telephony
 * wants signal or network reports, off otherwise: then the modem doesn't wake the AP for them at all. Per client. */
static void NasIndications(int on)
{
    unsigned char reg[] = { 0x13, 1, 0, 1, 0x18, 1, 0, 1, 0x19, 1, 0, 1, 0x1e, 1, 0, 1 };
    if (!g_nasUp)
        return;
    for (unsigned int i = 3; i < sizeof(reg); i += 4)
        reg[i] = on != 0;
    QmiSend(g_nasNode, g_nasPort, NAS_REGISTER_INDICATIONS, reg, sizeof(reg));
}

/* The signal thresholds: RSSI (GSM, WCDMA) and LTE RSRP at core_service's 5-bar edges (GSM -109 -103 -97 -91 -85,
 * WCDMA -112 -105 -99 -93 -87, LTE -120 -115 -110 -105 -97 dBm). Per client. */
static void NasRegister(void)
{
    static const signed char rssi[] = { -112, -109, -105, -103, -99, -97, -93, -91, -87, -85 };
    static const short rsrp[] = { -120, -115, -110, -105, -97 };
    unsigned char t[64];
    unsigned int n = 0;
    t[n++] = 0x10;
    t[n++] = 1 + sizeof(rssi);
    t[n++] = 0;
    t[n++] = sizeof(rssi);
    memcpy(t + n, rssi, sizeof(rssi));
    n += sizeof(rssi);
    t[n++] = 0x16;
    t[n++] = 1 + sizeof(rsrp);
    t[n++] = 0;
    t[n++] = sizeof(rsrp) / sizeof(rsrp[0]);
    for (unsigned int i = 0; i < sizeof(rsrp) / sizeof(rsrp[0]); i++) {
        t[n++] = (unsigned short)rsrp[i] & 0xff;
        t[n++] = (unsigned short)rsrp[i] >> 8;
    }
    NasIndications(WatchWanted());
    QmiSend(g_nasNode, g_nasPort, NAS_CONFIG_SIG_INFO, t, n);
}

/* The watch round soon: at once for calls, within NAS_DELAY_MS for network changes. */
static void WatchSoon(long long delay)
{
    if (g_nextWatch > NowMs() + delay)
        g_nextWatch = NowMs() + delay;
}

static void NasMessage(const unsigned char *d, size_t n)
{
    unsigned int mid = d[3] | d[4] << 8;
    if (d[0] == QMI_INDICATION && !WatchWanted()) {
        return; /* in flight when the filter changed */
    } else if (d[0] == QMI_INDICATION) {
        if (mid == NAS_SIG_INFO_IND) {
            g_evSig++;
            g_lastLevel = -1; /* a bar edge was crossed: report even a small change */
            WatchSoon(NAS_DELAY_MS);
        } else if (mid == NAS_SYS_INFO_IND || mid == NAS_SERVING_SYSTEM_IND || mid == NAS_PLMN_NAME_IND) {
            g_evNas++;
            WatchSoon(NAS_DELAY_MS);
        }
    } else if (d[0] == QMI_RESPONSE && (mid == NAS_REGISTER_INDICATIONS || mid == NAS_CONFIG_SIG_INFO)) {
        Log("nas: %s %s", mid == NAS_REGISTER_INDICATIONS ? "indications" : "signal thresholds",
            !QmiOk(d, n) ? "refused" : mid == NAS_REGISTER_INDICATIONS && !WatchWanted() ? "off" : "on");
    }
}

static void WmsRead(int index)
{
    unsigned char t[] = { 0x01, 5, 0, WMS_STORAGE_NV, index & 0xff, index >> 8 & 0xff, index >> 16 & 0xff,
                          index >> 24 & 0xff, 0x10, 1, 0, WMS_MODE_GW };
    g_wmsReading = index;
    WmsSend(WMS_RAW_READ, t, sizeof(t));
}

static void WmsDelete(int index)
{
    unsigned char t[] = { 0x01, 1, 0, WMS_STORAGE_NV, 0x10, 4, 0, index & 0xff, index >> 8 & 0xff,
                          index >> 16 & 0xff, index >> 24 & 0xff, 0x12, 1, 0, WMS_MODE_GW };
    Log("sms: deleting message %d (WMS)", index);
    WmsSend(WMS_DELETE, t, sizeof(t));
    /* The modem gives the next message the same index: it must count as new again (until 2026-12-17 every message
     * after a boot's first was ignored by both paths). */
    IndexDel(g_wmsKnown, &g_wmsKnownCount, index);
    PollSeenForget(index);
}

/* What is stored already: unread received messages (tag 1), then read ones (tag 0: a read the proxy didn't finish;
 * the modem answers an error when there are none). LIST needs the tag and refuses a message mode with it, and fails
 * before the SIM is ready: it runs when WMS appears and again when the SIM becomes ready. */
static void WmsList(void)
{
    static const unsigned char unread[] = { 0x01, 1, 0, WMS_STORAGE_NV, 0x11, 1, 0, 1 };
    static const unsigned char read[] = { 0x01, 1, 0, WMS_STORAGE_NV, 0x11, 1, 0, 0 };
    if (!g_wmsUp)
        return;
    WmsSend(WMS_LIST_MESSAGES, unread, sizeof(unread));
    WmsSend(WMS_LIST_MESSAGES, read, sizeof(read));
}

static void WmsReported(int index, const char *how)
{
    if (IndexIn(g_wmsKnown, g_wmsKnownCount, index) >= 0)
        return;
    Log("sms: WMS %s message %d", how, index);
    IndexAdd(g_wmsKnown, &g_wmsKnownCount, index);
    IndexAdd(g_wmsQueue, &g_wmsQueued, index);
    PollSeenForget(index);
}

static void WmsMessage(const unsigned char *d, size_t n)
{
    unsigned int mid = d[3] | d[4] << 8, l;
    const unsigned char *t;
    if (d[0] == QMI_INDICATION && mid == WMS_EVENT_REPORT) {
        g_evWms++;
        /* MT Message: storage, index. */
        if ((t = QmiTlv(d, n, 0x10, &l)) != NULL && l >= 5 && t[0] == WMS_STORAGE_NV)
            WmsReported(t[1] | t[2] << 8 | t[3] << 16 | t[4] << 24, "reports");
    } else if (d[0] != QMI_RESPONSE) {
        return;
    } else if (mid == WMS_EVENT_REPORT) {
        Log("sms: WMS reports %s", QmiOk(d, n) ? "on" : "refused");
    } else if (mid == WMS_LIST_MESSAGES) {
        /* Message List: count, then index (4) and tag (1) each; tags 0 and 1 are received messages. */
        int count = 0;
        if (QmiOk(d, n) && (t = QmiTlv(d, n, 0x01, &l)) != NULL && l >= 4) {
            unsigned int total = t[0] | t[1] << 8 | t[2] << 16 | (unsigned int)t[3] << 24;
            for (unsigned int i = 0; i < total && 4 + (i + 1) * 5 <= l; i++) {
                const unsigned char *e = t + 4 + i * 5;
                if (e[4] <= 1) {
                    WmsReported(e[0] | e[1] << 8 | e[2] << 16 | e[3] << 24, "lists");
                    count++;
                }
            }
        }
        Log("sms: WMS lists %d stored received message(s)%s", count, QmiOk(d, n) ? "" : " (list failed)");
    } else if (mid == WMS_RAW_READ && g_wmsReading >= 0) {
        /* Raw Message Data: tag, format, length, the PDU (with the SMSC address in front, as +CMGL gives it). */
        int index = g_wmsReading;
        g_wmsReading = -1;
        t = QmiTlv(d, n, 0x01, &l);
        unsigned int len = t != NULL && l >= 4 ? (unsigned int)(t[2] | t[3] << 8) : 0;
        if (!QmiOk(d, n) || len == 0 || len > l - 4 || len > (sizeof(g_wmsPdu) - 1) / 2 || 1u + t[4] >= len) {
            Log("sms: WMS read of message %d failed; left to the poll", index);
            IndexDel(g_wmsKnown, &g_wmsKnownCount, index);
            return;
        }
        for (unsigned int i = 0; i < len; i++)
            snprintf(g_wmsPdu + 2 * i, 3, "%02X", t[4 + i]);
        g_wmsTpduLen = (int)(len - 1 - t[4]);
        g_wmsReady = index;
        Log("sms: WMS read message %d (format %u, %u bytes)", index, t[1], len);
    } else if (mid == WMS_DELETE) {
        Log("sms: WMS delete %s", QmiOk(d, n) ? "done" : "failed");
    }
}

static void QmiInput(void)
{
    unsigned char buf[4096];
    struct sockaddr_qrtr sq;
    socklen_t sl = sizeof(sq);
    struct qrtr_packet pkt;
    ssize_t n = recvfrom(g_qrtr, buf, sizeof(buf), 0, (struct sockaddr *)&sq, &sl);
    if (n <= 0 || qrtr_decode(&pkt, buf, (size_t)n, &sq) < 0)
        return;
    if (pkt.type == QRTR_TYPE_NEW_SERVER && pkt.service == UIM_SERVICE) {
        static const unsigned char mask[] = { 0x01, 4, 0, 1, 0, 0, 0 }; /* card status */
        g_uimNode = pkt.node;
        g_uimPort = pkt.port;
        g_uimUp = 1;
        Log("uim: at %u:%u", g_uimNode, g_uimPort);
        QmiSend(g_uimNode, g_uimPort, UIM_REGISTER_EVENTS, mask, sizeof(mask));
    } else if (pkt.type == QRTR_TYPE_DEL_SERVER && pkt.service == UIM_SERVICE) {
        g_uimUp = 0;
        Log("uim: gone");
    } else if (pkt.type == QRTR_TYPE_DATA && g_uimUp && pkt.node == g_uimNode && pkt.port == g_uimPort &&
        pkt.data_len >= 7) {
        const unsigned char *d = pkt.data;
        unsigned int mid = d[3] | d[4] << 8;
        if (d[0] == QMI_INDICATION && mid == UIM_STATUS_CHANGE_IND) {
            g_evSim++;
            WatchSoon(0);
        } else if (d[0] == QMI_RESPONSE && mid == UIM_REGISTER_EVENTS) {
            Log("uim: card events %s", QmiOk(d, pkt.data_len) ? "on" : "refused");
        }
    } else if (pkt.type == QRTR_TYPE_NEW_SERVER && pkt.service == NAS_SERVICE) {
        g_nasNode = pkt.node;
        g_nasPort = pkt.port;
        g_nasUp = 1;
        Log("nas: at %u:%u", g_nasNode, g_nasPort);
        NasRegister();
    } else if (pkt.type == QRTR_TYPE_DEL_SERVER && pkt.service == NAS_SERVICE) {
        g_nasUp = 0;
        Log("nas: gone");
    } else if (pkt.type == QRTR_TYPE_DATA && g_nasUp && pkt.node == g_nasNode && pkt.port == g_nasPort &&
        pkt.data_len >= 7) {
        NasMessage(pkt.data, pkt.data_len);
    } else if (pkt.type == QRTR_TYPE_NEW_SERVER && pkt.service == WMS_SERVICE) {
        /* New MT message indicator on; then what is stored already. */
        static const unsigned char report[] = { 0x10, 1, 0, 1 };
        g_wmsNode = pkt.node;
        g_wmsPort = pkt.port;
        g_wmsUp = 1;
        g_wmsQueued = g_wmsKnownCount = 0;
        g_wmsReading = g_wmsReady = -1;
        Log("sms: WMS at %u:%u", g_wmsNode, g_wmsPort);
        WmsSend(WMS_EVENT_REPORT, report, sizeof(report));
        WmsList();
    } else if (pkt.type == QRTR_TYPE_DEL_SERVER && pkt.service == WMS_SERVICE) {
        g_wmsUp = 0;
        g_wmsQueued = g_wmsKnownCount = 0;
        g_wmsReading = g_wmsReady = -1;
        Log("sms: WMS gone");
    } else if (pkt.type == QRTR_TYPE_DATA && g_wmsUp && pkt.node == g_wmsNode && pkt.port == g_wmsPort &&
        pkt.data_len >= 7) {
        WmsMessage(pkt.data, pkt.data_len);
    } else if (pkt.type == QRTR_TYPE_NEW_SERVER && pkt.service == VOICE_SERVICE) {
        /* Call notification events (TLV 0x13) on. */
        static const unsigned char req[] = { QMI_REQUEST, 1, 0, VOICE_INDICATION_REGISTER, 0, 4, 0, 0x13, 1, 0, 1 };
        g_voiceNode = pkt.node;
        g_voicePort = pkt.port;
        g_voiceUp = 1;
        Log("voice: service at %u:%u, registering for call events", g_voiceNode, g_voicePort);
        qrtr_sendto(g_qrtr, g_voiceNode, g_voicePort, req, sizeof(req));
    } else if (pkt.type == QRTR_TYPE_DEL_SERVER && pkt.service == VOICE_SERVICE) {
        g_voiceUp = 0;
        Log("voice: service gone");
    } else if (pkt.type == QRTR_TYPE_DATA && g_voiceUp && pkt.node == g_voiceNode && pkt.port == g_voicePort &&
        pkt.data_len >= 7) {
        const unsigned char *d = pkt.data;
        unsigned int mid = d[3] | d[4] << 8;
        if (d[0] == QMI_INDICATION && mid == VOICE_ALL_CALL_STATUS_IND) {
            g_evVoice++;
            /* At once, or as soon as the command in flight is done. */
            g_nextWatch = 0;
        } else if (d[0] == QMI_RESPONSE && mid == VOICE_INDICATION_REGISTER) {
            /* Result TLV 0x02: <result u16><error u16>. */
            int ok = pkt.data_len >= 14 && d[7] == 0x02 && d[10] == 0 && d[11] == 0;
            Log("voice: call events %s", ok ? "on" : "refused");
        }
    }
}

int main(int argc, char **argv)
{
    if (argc > 1)
        g_ports[0].path = argv[1];
    if (argc > 2)
        g_linkPath = argv[2];
    if (argc > 3)
        g_ports[1].path = argv[3];
    g_log = fopen(LOG_PATH, "a");
    if (g_log != NULL)
        chmod(LOG_PATH, 0644);
    g_pty = MakePty();
    if (g_pty < 0)
        return 1;
    for (int i = 0; i < SLOTS; i++)
        OpenPort(i);
    DataInit();
    DataKillStale();
    QmiOpen();

    char buf[4096];
    for (;;) {
        struct pollfd fds[1 + SLOTS + DATA_CALLS + 1];
        int down = 0;
        fds[0] = (struct pollfd){ g_pty, POLLIN, 0 };
        for (int i = 0; i < SLOTS; i++) {
            fds[1 + i] = (struct pollfd){ g_ports[i].fd, POLLIN, 0 };
            down |= g_ports[i].fd < 0;
        }
        for (int i = 0; i < DATA_CALLS; i++)
            fds[1 + SLOTS + i] = (struct pollfd){ g_calls[i].fd, POLLIN, 0 };
        fds[1 + SLOTS + DATA_CALLS] = (struct pollfd){ g_qrtr, POLLIN, 0 };
        /* Asleep until the next round, the summary line or an unacknowledged message's deadline. */
        long long now = NowMs(), wake = g_nextWatch < g_nextSummary ? g_nextWatch : g_nextSummary;
        if (g_smsIndex >= 0 && g_smsDeadline < wake)
            wake = g_smsDeadline;
        long long until = wake - now;
        int timeout = down ? 1000 : g_state != IDLE ? 500 : until < 0 ? 0 : until > 3600000 ? 3600000 : (int)until;
        /* A message read from WMS goes to the library at the first idle moment, not after the next timeout. */
        if (g_wmsReady >= 0 && g_smsIndex < 0 && g_libraryUp && g_state == IDLE && g_queueHead == g_queueTail &&
            g_pduPort < 0 && g_ports[0].fd >= 0 && g_ports[0].bound)
            timeout = 0;
        /* Nor does a reported message wait for the next wake-up to be read (the read starts below, before the QMI
         * input of the same pass: with no timer that was up to a minute, 13.8 s on 2026-12-17). */
        if (g_wmsUp && g_wmsReading < 0 && g_wmsReady < 0 && g_smsIndex < 0 && g_wmsQueued > 0)
            timeout = 0;
        int n = poll(fds, 1 + SLOTS + DATA_CALLS + 1, timeout);
        if (n < 0 && errno != EINTR)
            return 1;

        for (int i = 0; i < SLOTS; i++) {
            if (g_ports[i].fd < 0)
                OpenPort(i);
        }
        if (g_state != IDLE && NowMs() > g_deadline) {
            Log(g_watch ? "watch: timeout" : "timeout");
            if (g_state == DATA && g_dataPending >= 0)
                DataStop(&g_calls[g_dataPending]);
            if (!g_watch)
                ToClient("ERROR");
            g_pduPort = -1;
            Finish();
        }
        if (g_restoreCfun && g_state == IDLE && g_queueHead == g_queueTail && g_pduPort < 0 && g_ports[0].fd >= 0 &&
            g_ports[0].bound) {
            g_restoreCfun = 0;
            Log("watch: radio power again after a modem restart (%s)", g_cfun);
            g_watch = 1;
            StartInternal(0, BuildNothing, 1, g_cfun);
        }
        /* The library's settings again after a card reset: SMS in PDU mode, stored for the watch (see g_smsWaiting),
         * and registration reports; after a modem restart also numeric errors (+CMEE=1: the library reads the codes,
         * and the restarted modem answers in words). Quiet, like the watch. */
        if (g_reapply && g_state == IDLE && g_queueHead == g_queueTail && g_pduPort < 0 && g_ports[0].fd >= 0 &&
            g_ports[0].bound) {
            g_reapply = 0;
            Log("watch: library settings again");
            g_watch = 1;
            StartInternal(0, BuildNothing, 6, "AT+CMEE=1", "AT+CMGF=0", "AT+CSMS=1", "AT+CNMI=1,1,0,1,1",
                "AT+CREG=2", "AT+CGREG=2");
        }
        /* Stored messages, in the receive storage (ME) and back to the library's own (SM) after. */
        if (g_state == IDLE && g_queueHead == g_queueTail && g_pduPort < 0 && g_ports[0].fd >= 0 &&
            g_ports[0].bound && g_libraryUp) {
            static char del[32];
            if (g_smsIndex >= 0 && NowMs() > g_smsDeadline) {
                Log("sms: message %d not acknowledged", g_smsIndex);
                if (g_smsFromWms)
                    IndexAdd(g_wmsQueue, &g_wmsQueued, g_smsIndex);
                g_smsIndex = -1;
            }
            if (g_wmsReady >= 0 && g_smsIndex < 0) {
                static char cmt[32];
                Log("sms: message %d to the library (WMS)", g_wmsReady);
                snprintf(cmt, sizeof(cmt), "+CMT: ,%d", g_wmsTpduLen);
                ToClientSms(cmt, g_wmsPdu);
                g_smsIndex = g_wmsReady;
                g_smsFromWms = 1;
                g_smsDeadline = NowMs() + SMS_ACK_MS;
                g_wmsReady = -1;
            } else if (g_smsDelete >= 0) {
                snprintf(del, sizeof(del), "AT+CMGD=%d", g_smsDelete);
                Log("sms: deleting stored message %d", g_smsDelete);
                g_smsDelete = -1;
                g_smsWaiting = 0;
                g_watch = 1;
                StartInternal(0, BuildNothing, 3, "AT+CPMS=\"ME\"", del, "AT+CPMS=\"SM\"");
            } else if (g_smsWaiting > 0 && g_smsIndex < 0) {
                g_watch = 1;
                StartInternal(0, BuildSmsFetch, 3, "AT+CPMS=\"ME\"", "AT+CMGL=4", "AT+CPMS=\"SM\"");
            }
        }
        if (g_state == IDLE && g_queueHead == g_queueTail && g_pduPort < 0 && g_ports[0].fd >= 0 &&
            g_ports[0].bound && NowMs() >= g_nextWatch) {
            g_nextWatch = g_lastCalls[0] != '\0' ? NowMs() + CALL_WATCH_MS : WatchWanted() ? NowMs() + SAFETY_WATCH_MS :
                NEVER;
            g_watch = 1;
            g_watchRounds++;
            /* No +CPMS?: incoming SMS come from WMS's event reports alone since 2026-12-17 (the S1 round: WMS reported
             * every message, the stored-message poll delivered none). Its fetch path below stays unused until removed. */
            StartInternal(0, BuildWatch, 9, "AT+CPIN?", "AT+CREG?", "AT+CGREG?", "AT+CEREG?", "AT+COPS?",
                "AT$QCRSRP?", "AT$QCRSRQ?", "AT+CSQ", "AT+CLCC");
        }
        /* The next reported message, read ahead while the library has none outstanding. */
        if (g_wmsUp && g_wmsReading < 0 && g_wmsReady < 0 && g_smsIndex < 0 && g_wmsQueued > 0) {
            int index = g_wmsQueue[0];
            IndexDel(g_wmsQueue, &g_wmsQueued, index);
            WmsRead(index);
        }
        if (NowMs() >= g_nextSummary) {
            if (g_nextSummary != 0)
                Log("qmi: in %d min: watch rounds %d, events voice %d, sms %d, network %d, signal %d, sim %d; filter %d",
                    QMI_SUMMARY_MS / 60000, g_watchRounds, g_evVoice, g_evWms, g_evNas, g_evSig, g_evSim, g_filter);
            g_watchRounds = g_evVoice = g_evWms = g_evNas = g_evSig = g_evSim = 0;
            g_nextSummary = NowMs() + QMI_SUMMARY_MS;
        }
        if (n <= 0)
            continue;
        if (g_qrtr >= 0 && (fds[1 + SLOTS + DATA_CALLS].revents & POLLIN))
            QmiInput();
        for (int i = 0; i < DATA_CALLS; i++)
            if (g_calls[i].fd >= 0 && fds[1 + SLOTS + i].fd == g_calls[i].fd &&
                (fds[1 + SLOTS + i].revents & (POLLIN | POLLHUP | POLLERR)))
                DataInput(&g_calls[i]);
        if (fds[0].revents & POLLIN) {
            ssize_t r = read(g_pty, buf, sizeof(buf));
            if (r > 0)
                ClientInput(buf, (size_t)r);
        }
        for (int i = 0; i < SLOTS; i++) {
            if (fds[1 + i].fd < 0 || !(fds[1 + i].revents & (POLLIN | POLLHUP | POLLERR)))
                continue;
            /* The modem went down (a restart recreates the channels): ERROR until it is back. A channel that hung up
             * is closed without a read, which on a dead glink channel blocks for good. */
            if (fds[1 + i].revents & (POLLHUP | POLLERR)) {
                ClosePort(i, "hangup");
                continue;
            }
            ssize_t r = read(g_ports[i].fd, buf, sizeof(buf));
            if (r > 0)
                ModemInput(i, buf, (size_t)r);
            else if (r == 0 || (errno != EINTR && errno != EAGAIN))
                ClosePort(i, r == 0 ? "eof" : strerror(errno));
        }
    }
}
