#include "configuration.h"
#if !MESHTASTIC_EXCLUDE_PERDOLINQUE

#include "PerdolinqueModule.h"

#include "Channels.h"
#include "CryptoEngine.h"
#include "MeshService.h"
#include "NodeDB.h"
#include "gps/RTC.h"
#include "mesh/Router.h"
#include "mesh/generated/meshtastic/mesh.pb.h"
#include "mesh/generated/meshtastic/portnums.pb.h"
#include "mesh/mesh-pb-constants.h"

#include <Arduino.h>
#include <cctype>
#include <cstdio>
#include <cstring>

bool PerdolinqueModule::txDisabled = false;
bool PerdolinqueModule::traceResponseDisabled = false;
bool PerdolinqueModule::traceMonitoringEnabled = true;

PerdolinqueModule *perdolinqueModule = nullptr;

static const char *kSetupChannelName = "setup";
static const char *kTraceChannelName = "trace";

PerdolinqueModule::PerdolinqueModule() : MeshModule("perdolinque")
{
    isPromiscuous = true;
    encryptedOk = false;
    loopbackOk = false;
    ensureChannels();
}

void PerdolinqueModule::ensureChannels()
{
    setupChannelIdx = findOrCreateChannel(kSetupChannelName);
    traceChannelIdx = findOrCreateChannel(kTraceChannelName);
}

int PerdolinqueModule::findChannelIndex(const char *name)
{
    for (int i = 0; i < channels.getNumChannels(); i++) {
        const meshtastic_Channel &c = channels.getByIndex(i);
        if (c.has_settings && strcasecmp(c.settings.name, name) == 0)
            return i;
    }
    return -1;
}

int PerdolinqueModule::findOrCreateChannel(const char *name)
{
    int idx = findChannelIndex(name);
    if (idx >= 0)
        return idx;

    for (int i = 0; i < channels.getNumChannels(); i++) {
        meshtastic_Channel c = channels.getByIndex(i);
        if (c.role == meshtastic_Channel_Role_DISABLED) {
            memset(&c.settings, 0, sizeof(c.settings));
            c.has_settings = true;
            strncpy(c.settings.name, name, sizeof(c.settings.name) - 1);
            c.settings.name[sizeof(c.settings.name) - 1] = '\0';
            c.settings.psk.bytes[0] = 1;
            c.settings.psk.size = 1;
            c.role = meshtastic_Channel_Role_SECONDARY;
            c.index = i;
            channels.setChannel(c);
            channels.onConfigChanged();
            nodeDB->saveToDisk(SEGMENT_CHANNELS);
            LOG_INFO("Perdolinque: created channel '%s' at index %d", name, i);
            return i;
        }
    }
    LOG_WARN("Perdolinque: no free channel slot available to create '%s'", name);
    return -1;
}

bool PerdolinqueModule::wantPacket(const meshtastic_MeshPacket *p)
{
    if (!p)
        return false;
    if (p->which_payload_variant != meshtastic_MeshPacket_decoded_tag)
        return false;
    auto port = p->decoded.portnum;
    return port == meshtastic_PortNum_TEXT_MESSAGE_APP || port == meshtastic_PortNum_TRACEROUTE_APP;
}

bool PerdolinqueModule::isFromLocalUser(const meshtastic_MeshPacket &mp)
{
    NodeNum self = nodeDB->getNodeNum();
    return mp.from == 0 || mp.from == self;
}

ProcessMessage PerdolinqueModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    if (mp.which_payload_variant != meshtastic_MeshPacket_decoded_tag)
        return ProcessMessage::CONTINUE;

    auto port = mp.decoded.portnum;

    if (port == meshtastic_PortNum_TRACEROUTE_APP) {
        monitorTraceRoute(mp);
        return ProcessMessage::CONTINUE;
    }

    if (port != meshtastic_PortNum_TEXT_MESSAGE_APP)
        return ProcessMessage::CONTINUE;

    if (setupChannelIdx < 0 || traceChannelIdx < 0)
        ensureChannels();

    if (mp.channel != setupChannelIdx && mp.channel != traceChannelIdx)
        return ProcessMessage::CONTINUE;

    if (!isFromLocalUser(mp))
        return ProcessMessage::CONTINUE;

    if (mp.decoded.payload.size == 0)
        return ProcessMessage::CONTINUE;

    char buf[240];
    size_t n = mp.decoded.payload.size;
    if (n > sizeof(buf) - 1)
        n = sizeof(buf) - 1;
    memcpy(buf, mp.decoded.payload.bytes, n);
    buf[n] = '\0';

    while (n > 0 && (buf[n - 1] == '\r' || buf[n - 1] == '\n' || buf[n - 1] == ' ' || buf[n - 1] == '\t')) {
        buf[--n] = '\0';
    }
    char *cmd = buf;
    while (*cmd == ' ' || *cmd == '\t')
        cmd++;
    if (*cmd == '\0')
        return ProcessMessage::CONTINUE;

    if (mp.channel == setupChannelIdx)
        processSetupCommand(mp, cmd);
    else if (mp.channel == traceChannelIdx)
        processTraceCommand(mp, cmd);

    return ProcessMessage::CONTINUE;
}

static int hexNibble(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

bool PerdolinqueModule::parseHexMac(const char *hex, uint8_t *out)
{
    int byteIdx = 0;
    int nibbleIdx = 0;
    uint8_t cur = 0;
    while (*hex && byteIdx < 6) {
        if (*hex == ':' || *hex == '-' || *hex == ' ') {
            hex++;
            continue;
        }
        int n = hexNibble(*hex);
        if (n < 0)
            return false;
        cur = (uint8_t)((cur << 4) | (uint8_t)n);
        nibbleIdx++;
        if (nibbleIdx == 2) {
            out[byteIdx++] = cur;
            cur = 0;
            nibbleIdx = 0;
        }
        hex++;
    }
    return byteIdx == 6 && nibbleIdx == 0 && *hex == '\0';
}

void PerdolinqueModule::generateRandomMac(uint8_t *out)
{
    for (int i = 0; i < 6; i++) {
        out[i] = (uint8_t)random(0, 256);
    }
    // Ensure the MAC is locally administered and unicast.
    out[0] = (uint8_t)((out[0] & 0xFC) | 0x02);
}

void PerdolinqueModule::applyNewMac(const uint8_t *mac)
{
    memcpy(owner.macaddr, mac, sizeof(owner.macaddr));

    NodeNum newNum =
        ((NodeNum)mac[2] << 24) | ((NodeNum)mac[3] << 16) | ((NodeNum)mac[4] << 8) | (NodeNum)mac[5];
    if (newNum < 4)
        newNum += 4;
    if (newNum == NODENUM_BROADCAST)
        newNum -= 1;
    myNodeInfo.my_node_num = newNum;

    snprintf(owner.id, sizeof(owner.id), "!%08x", (unsigned)newNum);
    snprintf(owner.long_name, sizeof(owner.long_name), "Meshtastic %04x", (unsigned)(newNum & 0xFFFF));
    snprintf(owner.short_name, sizeof(owner.short_name), "%04x", (unsigned)(newNum & 0xFFFF));

#if !(MESHTASTIC_EXCLUDE_PKI_KEYGEN) && !(MESHTASTIC_EXCLUDE_PKI)
    if (crypto) {
        crypto->generateKeyPair(config.security.public_key.bytes, config.security.private_key.bytes);
        config.security.public_key.size = 32;
        config.security.private_key.size = 32;
        owner.public_key.size = 32;
        memcpy(owner.public_key.bytes, config.security.public_key.bytes, 32);
    }
#endif

    nodeDB->saveToDisk(SEGMENT_DEVICESTATE | SEGMENT_CONFIG | SEGMENT_NODEDATABASE);
}

void PerdolinqueModule::processSetupCommand(const meshtastic_MeshPacket &mp, char *cmd)
{
    LOG_INFO("Perdolinque setup cmd: '%s'", cmd);
    (void)mp;

    if (strncmp(cmd, "mac_", 4) == 0) {
        const char *arg = cmd + 4;
        uint8_t mac[6];
        if (strcasecmp(arg, "rnd") == 0) {
            generateRandomMac(mac);
        } else if (!parseHexMac(arg, mac)) {
            replyOnChannel((uint8_t)setupChannelIdx,
                           "setup: invalid MAC. Use mac_aabbccddeeff or mac_rnd");
            return;
        }
        applyNewMac(mac);
        char ack[200];
        NodeNum nn = nodeDB->getNodeNum();
        snprintf(ack, sizeof(ack),
                 "setup OK: MAC=%02x%02x%02x%02x%02x%02x id=!%08x short=%04x long='Meshtastic %04x'. "
                 "Keys regenerated. Reboot recommended.",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], (unsigned)nn,
                 (unsigned)(nn & 0xFFFF), (unsigned)(nn & 0xFFFF));
        replyOnChannel((uint8_t)setupChannelIdx, ack);
        return;
    }

    if (strcasecmp(cmd, "tx_off") == 0) {
        txDisabled = true;
        replyOnChannel((uint8_t)setupChannelIdx, "setup OK: TX disabled");
        return;
    }
    if (strcasecmp(cmd, "tx_on") == 0) {
        txDisabled = false;
        replyOnChannel((uint8_t)setupChannelIdx, "setup OK: TX enabled");
        return;
    }
    if (strcasecmp(cmd, "traceoff") == 0) {
        traceResponseDisabled = true;
        replyOnChannel((uint8_t)setupChannelIdx, "setup OK: traceroute responses disabled");
        return;
    }
    if (strcasecmp(cmd, "traceon") == 0) {
        traceResponseDisabled = false;
        replyOnChannel((uint8_t)setupChannelIdx, "setup OK: traceroute responses enabled");
        return;
    }

    replyOnChannel((uint8_t)setupChannelIdx,
                   "setup: unknown command. Try mac_<12hex>, mac_rnd, tx_on, tx_off, traceon, traceoff");
}

void PerdolinqueModule::processTraceCommand(const meshtastic_MeshPacket &mp, char *cmd)
{
    LOG_INFO("Perdolinque trace cmd: '%s'", cmd);
    (void)mp;

    if (strcasecmp(cmd, "off") == 0) {
        traceMonitoringEnabled = false;
        replyOnChannel((uint8_t)traceChannelIdx, "trace OK: monitoring OFF");
        return;
    }
    if (strcasecmp(cmd, "on") == 0) {
        traceMonitoringEnabled = true;
        replyOnChannel((uint8_t)traceChannelIdx, "trace OK: monitoring ON");
        return;
    }
    // Anything else in the trace channel is treated as informational and ignored,
    // so that our own emitted trace summaries don't bounce back as command errors.
}

static const char *perdNodeShortName(NodeNum n)
{
    static char fallback[12];
    meshtastic_NodeInfoLite *info = nodeDB->getMeshNode(n);
    if (info && info->has_user) {
        if (info->user.short_name[0])
            return info->user.short_name;
        if (info->user.long_name[0])
            return info->user.long_name;
    }
    snprintf(fallback, sizeof(fallback), "0x%08x", (unsigned)n);
    return fallback;
}

void PerdolinqueModule::monitorTraceRoute(const meshtastic_MeshPacket &mp)
{
    if (!traceMonitoringEnabled || traceChannelIdx < 0)
        return;

    meshtastic_RouteDiscovery rd = meshtastic_RouteDiscovery_init_zero;
    if (!pb_decode_from_bytes(mp.decoded.payload.bytes, mp.decoded.payload.size,
                              &meshtastic_RouteDiscovery_msg, &rd)) {
        return;
    }

    bool isResponse = (mp.decoded.request_id != 0);

    char body[230];
    int wrote = snprintf(body, sizeof(body), "%s %s -> %s",
                         isResponse ? "TRACE-RESP" : "TRACE-REQ",
                         perdNodeShortName(mp.from), perdNodeShortName(mp.to));

    if (rd.route_count > 0 && wrote < (int)sizeof(body) - 4) {
        wrote += snprintf(body + wrote, sizeof(body) - wrote, " via [");
        for (uint8_t i = 0; i < rd.route_count && wrote < (int)sizeof(body) - 8; i++) {
            wrote += snprintf(body + wrote, sizeof(body) - wrote, "%s%s", i ? "," : "",
                              perdNodeShortName(rd.route[i]));
        }
        if (wrote < (int)sizeof(body) - 2)
            wrote += snprintf(body + wrote, sizeof(body) - wrote, "]");
    }
    if (rd.route_back_count > 0 && wrote < (int)sizeof(body) - 4) {
        wrote += snprintf(body + wrote, sizeof(body) - wrote, " back [");
        for (uint8_t i = 0; i < rd.route_back_count && wrote < (int)sizeof(body) - 8; i++) {
            wrote += snprintf(body + wrote, sizeof(body) - wrote, "%s%s", i ? "," : "",
                              perdNodeShortName(rd.route_back[i]));
        }
        if (wrote < (int)sizeof(body) - 2)
            wrote += snprintf(body + wrote, sizeof(body) - wrote, "]");
    }

    meshtastic_MeshPacket *p = packetPool.allocZeroed();
    if (!p)
        return;
    p->id = generatePacketId();
    p->from = mp.from;
    p->to = nodeDB->getNodeNum();
    p->channel = (uint8_t)traceChannelIdx;
    p->rx_time = getValidTime(RTCQualityFromNet);
    p->which_payload_variant = meshtastic_MeshPacket_decoded_tag;
    p->decoded.portnum = meshtastic_PortNum_TEXT_MESSAGE_APP;
    size_t blen = strlen(body);
    if (blen > sizeof(p->decoded.payload.bytes))
        blen = sizeof(p->decoded.payload.bytes);
    memcpy(p->decoded.payload.bytes, body, blen);
    p->decoded.payload.size = blen;
    if (service)
        service->sendToPhone(p);
    else
        packetPool.release(p);
}

void PerdolinqueModule::replyOnChannel(uint8_t channelIdx, const char *text)
{
    if (!service || !text)
        return;
    meshtastic_MeshPacket *p = packetPool.allocZeroed();
    if (!p)
        return;
    p->id = generatePacketId();
    p->from = nodeDB->getNodeNum();
    p->to = nodeDB->getNodeNum();
    p->channel = channelIdx;
    p->rx_time = getValidTime(RTCQualityFromNet);
    p->which_payload_variant = meshtastic_MeshPacket_decoded_tag;
    p->decoded.portnum = meshtastic_PortNum_TEXT_MESSAGE_APP;
    size_t len = strlen(text);
    if (len > sizeof(p->decoded.payload.bytes))
        len = sizeof(p->decoded.payload.bytes);
    memcpy(p->decoded.payload.bytes, text, len);
    p->decoded.payload.size = len;
    service->sendToPhone(p);
}

#endif // !MESHTASTIC_EXCLUDE_PERDOLINQUE
