#pragma once
#include "configuration.h"
#if !MESHTASTIC_EXCLUDE_PERDOLINQUE

#include "MeshModule.h"
#include "mesh/generated/meshtastic/mesh.pb.h"

/**
 * Perdolinque control module.
 *
 * Provides two virtual chat channels — "setup" and "trace" — that the user can
 * interact with from a Meshtastic phone client to control the device:
 *
 *   setup channel:
 *     mac_aabbccddeeff   - set MAC address (regenerates node id, names, keys)
 *     mac_rnd            - set a random MAC address (locally administered)
 *     tx_off / tx_on     - disable / enable LoRa transmission
 *     traceoff / traceon - disable / enable responses to TraceRoute requests
 *
 *   trace channel:
 *     each TraceRoute packet seen by this device is delivered as a text
 *     message into this chat showing source, destination and route. Sending
 *     "off" or "on" in this chat toggles the local monitoring.
 */
class PerdolinqueModule : public MeshModule
{
  public:
    PerdolinqueModule();

    bool wantPacket(const meshtastic_MeshPacket *p) override;
    ProcessMessage handleReceived(const meshtastic_MeshPacket &mp) override;

    // Global flags queried from other firmware components (Router, TraceRouteModule).
    static bool isTxDisabled() { return txDisabled; }
    static bool isTraceResponseDisabled() { return traceResponseDisabled; }
    static bool isTraceMonitoringEnabled() { return traceMonitoringEnabled; }

  private:
    void ensureChannels();
    int findChannelIndex(const char *name);
    int findOrCreateChannel(const char *name);

    bool isFromLocalUser(const meshtastic_MeshPacket &mp);

    void processSetupCommand(const meshtastic_MeshPacket &mp, char *cmd);
    void processTraceCommand(const meshtastic_MeshPacket &mp, char *cmd);
    void monitorTraceRoute(const meshtastic_MeshPacket &mp);

    void replyOnChannel(uint8_t channelIdx, const char *text);

    static bool parseHexMac(const char *hex, uint8_t *out);
    static void generateRandomMac(uint8_t *out);
    void applyNewMac(const uint8_t *mac);

    static bool txDisabled;
    static bool traceResponseDisabled;
    static bool traceMonitoringEnabled;

    int8_t setupChannelIdx = -1;
    int8_t traceChannelIdx = -1;
};

extern PerdolinqueModule *perdolinqueModule;

#endif // !MESHTASTIC_EXCLUDE_PERDOLINQUE
