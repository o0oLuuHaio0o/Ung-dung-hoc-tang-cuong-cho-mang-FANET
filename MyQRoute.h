#ifndef __MYQROUTE_H
#define __MYQROUTE_H

#include <cfloat>
#include <cstdint>
#include <map>
#include <vector>

#include <omnetpp.h>
#include "inet/common/INETDefs.h"
#include "inet/common/TlvOptions_m.h"
#include "inet/common/geometry/common/Coord.h"
#include "inet/common/packet/Packet.h"
#include "inet/mobility/contract/IMobility.h"
#include "inet/networklayer/common/InterfaceTable.h"
#include "inet/networklayer/contract/INetfilter.h"
#include "inet/networklayer/contract/IRoute.h"
#include "inet/networklayer/contract/ipv4/Ipv4Address.h"
#include "inet/networklayer/ipv4/Ipv4Header_m.h"
#include "inet/networklayer/ipv4/Ipv4Route.h"
#include "inet/networklayer/ipv4/Ipv4RoutingTable.h"
#include "inet/transportlayer/contract/udp/UdpSocket.h"
#include "inet/queueing/contract/IPacketQueue.h"
#include "MyQRouteMsg_m.h"

class MyQRoute : public omnetpp::cSimpleModule,
                 public inet::UdpSocket::ICallback,
                 public inet::NetfilterBase::HookBase
{
  protected:
    struct NeighborInfo {
        inet::Coord position;
        inet::Coord velocity;
        int queueLength = 0;
        double maxQ = 0;
        bool hasWayOut = false;
        int advertisedNeighborCount = 0;
        omnetpp::simtime_t lastUpdateTime = 0;
    };

    struct QueuedDatagram {
        inet::Packet *packet = nullptr;
        omnetpp::simtime_t enqueueTime = 0;
    };

    struct VisitedPath {
        bool present = false;
        bool valid = false;
        bool overflow = false;

        uint32_t dataId = 0;
        std::vector<inet::Ipv4Address> addresses;
    };

    struct DataKey {
        inet::Ipv4Address sourceAddress;
        uint32_t dataId = 0;

        bool operator<(const DataKey& other) const
        {
            if (sourceAddress.getInt() != other.sourceAddress.getInt())
                return sourceAddress.getInt() < other.sourceAddress.getInt();
            return dataId < other.dataId;
        }
    };

    struct ForwardRecord {
        inet::Ipv4Address previousHop;
        inet::Ipv4Address nextHop;

        omnetpp::simtime_t receiveTime = 0;
        omnetpp::simtime_t sendTime = 0;

        bool hasBeenForwarded = false;
        bool timeoutPenaltyApplied = false;
    };

    inet::UdpSocket socket;
    inet::Ipv4RoutingTable *routingTable = nullptr;
    inet::INetfilter *networkProtocol = nullptr;
    inet::IInterfaceTable *interfaceTable = nullptr;
    inet::IMobility *mobility = nullptr;
    inet::NetworkInterface *wlanInterface = nullptr;

    inet::Ipv4Address myIpAddress;
    inet::Ipv4Address baseStationAddress;
    inet::Ipv4Address broadcastAddress;
    int wlanInterfaceId = -1;
    inet::queueing::IPacketQueue *macPendingQueue = nullptr;

    bool isBaseStation = false;
    int localPort = 654;

    omnetpp::simtime_t helloInterval;
    omnetpp::simtime_t maxJitter;
    omnetpp::simtime_t neighborTimeout;
    omnetpp::simtime_t maintenanceInterval;
    omnetpp::simtime_t packetQueueTimeout;
    omnetpp::simtime_t ackTimeout;
    omnetpp::simtime_t ackRecordLifetime;

    double radioRange = 200;
    int queueCapacity = 50;
    int maxPendingPackets = 100;

    double alpha = 0.5;
    double gamma = 0.8;
    double ackAlpha = 0.4;
    double epsilon = 0.1;
    double successReward = 1.0;
    double timeoutPenalty = -1.5;

    double letWeight = 0.4;
    double queueWeight = 0.2;
    double distanceWeight = 0.4;
    double densityReward = 0.3;
    int densityThreshold = 3;

    double sharedQLearningRate = 0.4;
    inet::Coord basePosition;
    bool enableVisitedOption = true;
    bool dropOnVisitedOverflow = false;
    int visitedOptionType = 158;
    int maxVisitedAddresses = 8;

    std::map<inet::Ipv4Address, NeighborInfo> neighborTable;
    std::map<inet::Ipv4Address, double> qTable;
    std::multimap<inet::Ipv4Address, QueuedDatagram> delayedPackets;
    std::map<DataKey, ForwardRecord> dataForwardTable;
    std::map<DataKey, omnetpp::simtime_t> deliveredDataCache;

    uint32_t nextDataId = 1;

    bool routeActive = false;
    inet::Ipv4Address currentNextHop;

    omnetpp::cMessage *helloTimer = nullptr;
    omnetpp::cMessage *maintenanceTimer = nullptr;

  protected:
    virtual int numInitStages() const override { return inet::NUM_INIT_STAGES; }
    virtual void initialize(int stage) override;
    virtual void handleMessage(omnetpp::cMessage *msg) override;
    virtual void finish() override;
    inet::Ipv4Address getEffectiveSourceAddress(const inet::Ipv4Header& header) const;

    virtual inet::INetfilter::IHook::Result datagramLocalOutHook(inet::Packet *datagram) override;
    virtual inet::INetfilter::IHook::Result datagramPreRoutingHook(inet::Packet *datagram) override;
    virtual inet::INetfilter::IHook::Result datagramForwardHook(inet::Packet *datagram) override;
    virtual inet::INetfilter::IHook::Result datagramPostRoutingHook(inet::Packet *datagram) override;
    virtual inet::INetfilter::IHook::Result datagramLocalInHook(inet::Packet *datagram) override;

    virtual void socketDataArrived(inet::UdpSocket *socket, inet::Packet *packet) override;
    virtual void socketErrorArrived(inet::UdpSocket *socket, inet::Indication *indication) override;
    virtual void socketClosed(inet::UdpSocket *socket) override {}

    bool isOwnProtocolPacket(const inet::Packet *packet) const;

    inet::Coord getPosition() const;
    inet::Coord getVelocity() const;
    double distanceToBase(const inet::Coord& position) const;

    void sendHello();
    void processHello(const inet::Ptr<const Ql::QlHello>& hello,
                      const inet::Ipv4Address& senderIp);
    bool computeHasWayOut() const;
    double getMaximumQ() const;
    void updateHelloChunkLength(const inet::Ptr<Ql::QlHello>& hello) const;
    void addInterfaceRequest(inet::Packet *packet);

    double calculateLET(const NeighborInfo& neighbor) const;
    double calculateReward(const NeighborInfo& neighbor) const;
    void purgeNeighbors();
    bool isNeighborAlive(const inet::Ipv4Address& address) const;

    bool containsAddress(const std::vector<inet::Ipv4Address>& addresses,
                         const inet::Ipv4Address& address) const;
    inet::Ipv4Address selectNextHop(const std::vector<inet::Ipv4Address>& visitedAddresses);

    inet::Ipv4Route *findOwnRouteToBase() const;
    void installOrUpdateRouteToBase(const inet::Ipv4Address& nextHop);
    void invalidateRouteToBase(const char *reason);

    inet::INetfilter::IHook::Result ensureRouteForDatagram(inet::Packet *datagram);
    bool queueDatagram(inet::Packet *datagram, const inet::Ipv4Address& destination);
    void reinjectQueuedDatagrams(const inet::Ipv4Address& destination);
    void purgeQueuedDatagrams();
    void dropAllQueuedDatagrams();

    DataKey makeDataKey(const inet::Ipv4Address& sourceAddress,
                        uint32_t dataId) const;
    uint32_t allocateDataId();
    bool createForwardRecord(const DataKey& key,
                             const inet::Ipv4Address& previousHop);
    void prepareDataForwarding(const DataKey& key,
                               const inet::Ipv4Address& nextHop);
    void markDataTransmitted(const DataKey& key);
    void eraseForwardRecordForDatagram(const inet::Packet *datagram);
    void checkAckTimeouts();
    void purgeDeliveredDataCache();

    void applyAckReward(const inet::Ipv4Address& nextHop);
    void applyTimeoutPenalty(const inet::Ipv4Address& nextHop);
    void sendAck(const DataKey& key, const inet::Ipv4Address& destination);
    void createAckAtBase(const DataKey& key,
                         const inet::Ipv4Address& previousHop);
    void processAck(const inet::Ptr<const Ql::QlAck>& ack,
                    const inet::Ipv4Address& senderIp);

    VisitedPath readVisitedPath(const inet::Ipv4Header& ipv4Header) const;
    std::vector<uint8_t> readOptionBytes(const inet::TlvOptionBase& option) const;
    void writeOptionBytes(inet::TlvOptionBase& option,
                          const std::vector<uint8_t>& bytes) const;
    int calculateMaximumVisitedAddresses(const inet::Ipv4Header& ipv4Header) const;
    bool appendVisitedAddress(inet::Packet *datagram,
                              const inet::Ipv4Address& address,
                              uint32_t dataIdIfAbsent = 0);
    void logVisitedPath(const inet::Ipv4Header& ipv4Header) const;
    int getMacQueueLength() const;
    int getMacQueueCapacity() const;
  public:
    MyQRoute() = default;
    virtual ~MyQRoute();
};

#endif
