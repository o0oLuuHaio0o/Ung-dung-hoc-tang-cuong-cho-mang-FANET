#include "MyQRoute.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "inet/common/ModuleAccess.h"
#include "inet/linklayer/common/InterfaceTag_m.h"
#include "inet/networklayer/common/L3AddressTag_m.h"
#include "inet/networklayer/ipv4/Ipv4InterfaceData.h"

using namespace omnetpp;

Define_Module(MyQRoute);

MyQRoute::~MyQRoute()
{
    if (helloTimer != nullptr)
        cancelAndDelete(helloTimer);
    if (maintenanceTimer != nullptr)
        cancelAndDelete(maintenanceTimer);

    helloTimer = nullptr;
    maintenanceTimer = nullptr;
}

void MyQRoute::initialize(int stage)
{
    if (stage != inet::INITSTAGE_ROUTING_PROTOCOLS)
        return;

    isBaseStation = par("isBaseStation");
    baseStationAddress = inet::Ipv4Address(par("baseStationAddress").stringValue());
    broadcastAddress = inet::Ipv4Address(par("broadcastAddress").stringValue());
    localPort = par("localPort");

    helloInterval = par("helloInterval");
    maxJitter = par("maxJitter");
    neighborTimeout = par("neighborTimeout");
    maintenanceInterval = par("maintenanceInterval");
    packetQueueTimeout = par("packetQueueTimeout");
    ackTimeout = par("ackTimeout");
    ackRecordLifetime = par("ackRecordLifetime");

    radioRange = par("radioRange").doubleValue();
    queueCapacity = par("queueCapacity");
    maxPendingPackets = par("maxPendingPackets");

    alpha = par("alpha");
    gamma = par("gamma");
    ackAlpha = par("ackAlpha");
    epsilon = par("epsilon");
    successReward = par("successReward");
    timeoutPenalty = par("timeoutPenalty");

    letWeight = par("letWeight");
    queueWeight = par("queueWeight");
    distanceWeight = par("distanceWeight");
    densityReward = par("densityReward");
    densityThreshold = par("densityThreshold");
    sharedQLearningRate = par("sharedQLearningRate");

    basePosition = inet::Coord(par("baseX").doubleValue(),
                               par("baseY").doubleValue(),
                               par("baseZ").doubleValue());

    enableVisitedOption = par("enableVisitedOption");
    dropOnVisitedOverflow = par("dropOnVisitedOverflow");
    visitedOptionType = par("visitedOptionType");
    maxVisitedAddresses = par("maxVisitedAddresses");

    if (visitedOptionType < 2 || visitedOptionType > 255)
        throw cRuntimeError("MyQRoute: visitedOptionType phai nam trong [2, 255]");

    if (maxVisitedAddresses < 1)
        throw cRuntimeError("MyQRoute: maxVisitedAddresses phai lon hon 0");

    if (maxVisitedAddresses > 8) {
        EV_WARN << "MyQRoute: maxVisitedAddresses=" << maxVisitedAddresses
                << " duoc gioi han lai thanh 8 vi option co them dataId" << endl;
        maxVisitedAddresses = 8;
    }

    if (ackTimeout <= SIMTIME_ZERO)
        throw cRuntimeError("MyQRoute: ackTimeout phai lon hon 0");

    if (ackRecordLifetime <= ackTimeout)
        throw cRuntimeError("MyQRoute: ackRecordLifetime phai lon hon ackTimeout");

//    if (ackAlpha <= 0.0 || ackAlpha > 1.0)
//        throw cRuntimeError("MyQRoute: ackAlpha phai nam trong (0, 1]");

//    if (sharedQLearningRate < 0.0 || sharedQLearningRate > 1.0)
//        throw cRuntimeError("MyQRoute: sharedQLearningRate phai nam trong [0, 1]");

    if (!enableVisitedOption)
        EV_WARN << "MyQRoute: enableVisitedOption=false thi khong the tao dataId/ACK nguoc" << endl;

    if (dropOnVisitedOverflow)
        EV_WARN << "MyQRoute: dropOnVisitedOverflow bi bo qua; ban moi dung cua so truot 8 node" << endl;

    routingTable = inet::getModuleFromPar<inet::Ipv4RoutingTable>(
        par("routingTableModule"), this);
    networkProtocol = inet::getModuleFromPar<inet::INetfilter>(
        par("networkProtocolModule"), this);
    interfaceTable = inet::getModuleFromPar<inet::IInterfaceTable>(
        par("interfaceTableModule"), this);
    mobility = inet::getModuleFromPar<inet::IMobility>(par("mobilityModule"), this);

    wlanInterface = interfaceTable->findInterfaceByName(par("interface").stringValue());
    if (wlanInterface == nullptr)
        throw cRuntimeError("MyQRoute: khong tim thay interface '%s'",
                            par("interface").stringValue());

    wlanInterfaceId = wlanInterface->getInterfaceId();
    auto ipv4Data = wlanInterface->getProtocolData<inet::Ipv4InterfaceData>();
    myIpAddress = ipv4Data->getIPAddress();

    if (myIpAddress.isUnspecified())
        throw cRuntimeError("MyQRoute: dia chi IPv4 chua duoc cau hinh");
    omnetpp::cModule *host = getParentModule();

    omnetpp::cModule *wlan =
        host->getSubmodule("wlan", 0);

    omnetpp::cModule *mac =
        wlan != nullptr
            ? wlan->getSubmodule("mac")
            : nullptr;

    omnetpp::cModule *dcf =
        mac != nullptr
            ? mac->getSubmodule("dcf")
            : nullptr;

    omnetpp::cModule *channelAccess =
        dcf != nullptr
            ? dcf->getSubmodule("channelAccess")
            : nullptr;

    omnetpp::cModule *queueModule =
        channelAccess != nullptr
            ? channelAccess->getSubmodule("pendingQueue")
            : nullptr;

    macPendingQueue =
        dynamic_cast<inet::queueing::IPacketQueue *>(queueModule);

    if (macPendingQueue == nullptr) {
        throw cRuntimeError(
            "MyQRoute: khong tim thay hang doi MAC tai "
            "wlan[0].mac.dcf.channelAccess.pendingQueue");
    }
    socket.setOutputGate(gate("socketOut"));
    socket.setCallback(this);
    socket.setBroadcast(true);
    socket.setTimeToLive(1);
    socket.setMulticastOutputInterface(wlanInterfaceId);
    socket.bind(localPort);

    networkProtocol->registerHook(0, this);

    helloTimer = new cMessage("qlHelloTimer");
    maintenanceTimer = new cMessage("qlMaintenanceTimer");

    scheduleAt(simTime() + uniform(0, maxJitter.dbl()), helloTimer);
    scheduleAt(simTime() + maintenanceInterval, maintenanceTimer);
}
int MyQRoute::getMacQueueLength() const
{
    if (macPendingQueue == nullptr)
        return 0;

    return macPendingQueue->getNumPackets();
}
int MyQRoute::getMacQueueCapacity() const
{
    if (macPendingQueue == nullptr)
        return std::max(1, queueCapacity);

    const int capacity =
        macPendingQueue->getMaxNumPackets();
    if (capacity <= 0)
        return std::max(1, queueCapacity);

    return capacity;
}
void MyQRoute::handleMessage(cMessage *msg)
{
    if (msg->isSelfMessage()) {
        if (msg == helloTimer) {
            sendHello();
            scheduleAt(simTime() + helloInterval + uniform(0, maxJitter.dbl()), helloTimer);
        }
        else if (msg == maintenanceTimer) {
            purgeNeighbors();
            purgeQueuedDatagrams();
            checkAckTimeouts();
            purgeDeliveredDataCache();

            if (!isBaseStation && routeActive &&
                (currentNextHop.isUnspecified() || !isNeighborAlive(currentNextHop)))
            {
                invalidateRouteToBase("current next hop is no longer alive");
            }
            if (!isBaseStation && !delayedPackets.empty())
                reinjectQueuedDatagrams(baseStationAddress);

            scheduleAt(simTime() + maintenanceInterval, maintenanceTimer);
        }
        else
            delete msg;
    }
    else if (msg->arrivedOn("socketIn"))
        socket.processMessage(msg);
    else
        delete msg;
}
inet::Ipv4Address MyQRoute::getEffectiveSourceAddress(
    const inet::Ipv4Header& header) const
{
    const inet::Ipv4Address source = header.getSrcAddress();

    return source.isUnspecified()
        ? myIpAddress
        : source;
}
bool MyQRoute::isOwnProtocolPacket(const inet::Packet *packet) const
{
    return packet != nullptr && std::strncmp(packet->getName(), "QL_", 3) == 0;
}

inet::Coord MyQRoute::getPosition() const
{
    return mobility == nullptr ? inet::Coord::ZERO : mobility->getCurrentPosition();
}

inet::Coord MyQRoute::getVelocity() const
{
    return mobility == nullptr ? inet::Coord::ZERO : mobility->getCurrentVelocity();
}

double MyQRoute::distanceToBase(const inet::Coord& position) const
{
    return position.distance(basePosition);
}

void MyQRoute::sendHello()
{
    Enter_Method_Silent();

    auto hello = inet::makeShared<Ql::QlHello>();
    const inet::Coord position = getPosition();
    const inet::Coord velocity = getVelocity();

    hello->setSourceAddr(myIpAddress);
    hello->setPosX(position.x);
    hello->setPosY(position.y);
    hello->setPosZ(position.z);
    hello->setVecX(velocity.x);
    hello->setVecY(velocity.y);
    hello->setVecZ(velocity.z);
    hello->setQueueLength(getMacQueueLength());
    hello->setMaxQ(getMaximumQ());
    hello->setHasWayOut(computeHasWayOut());

    int aliveNeighborCount = 0;
    for (const auto& item : neighborTable) {
        if (isNeighborAlive(item.first))
            aliveNeighborCount++;
    }
    hello->setNeighborCount(aliveNeighborCount);
    std::vector<std::pair<inet::Ipv4Address, double>> negativeExperiences;
    for (const auto& item : neighborTable) {
        const inet::Ipv4Address& address = item.first;
        if (!isNeighborAlive(address))
            continue;

        const auto qIt = qTable.find(address);
        if (qIt != qTable.end() && qIt->second < 0.0)
            negativeExperiences.emplace_back(address, qIt->second);
    }

    hello->setSharedAddressesArraySize(negativeExperiences.size());
    hello->setSharedQValuesArraySize(negativeExperiences.size());
    for (size_t i = 0; i < negativeExperiences.size(); ++i) {
        hello->setSharedAddresses(i, negativeExperiences[i].first);
        hello->setSharedQValues(i, negativeExperiences[i].second);
    }

    updateHelloChunkLength(hello);

    auto packet = new inet::Packet("QL_HELLO");
    packet->insertAtBack(hello);
    addInterfaceRequest(packet);
    socket.sendTo(packet, broadcastAddress, localPort);
}

void MyQRoute::processHello(const inet::Ptr<const Ql::QlHello>& hello,
                            const inet::Ipv4Address& senderIp)
{
    if (senderIp.isUnspecified() || senderIp == myIpAddress)
        return;

    if (!hello->getSourceAddr().isUnspecified() &&
        hello->getSourceAddr() != senderIp)
    {
        EV_WARN << "MyQRoute: HELLO sourceAddr=" << hello->getSourceAddr()
                << " khac dia chi IP thuc te=" << senderIp << endl;
    }

    NeighborInfo neighbor;
    neighbor.position = inet::Coord(hello->getPosX(), hello->getPosY(), hello->getPosZ());
    neighbor.velocity = inet::Coord(hello->getVecX(), hello->getVecY(), hello->getVecZ());
    neighbor.queueLength = hello->getQueueLength();
    neighbor.maxQ = hello->getMaxQ();
    neighbor.hasWayOut = hello->getHasWayOut();
    neighbor.advertisedNeighborCount = hello->getNeighborCount();
    neighbor.lastUpdateTime = simTime();

    neighborTable[senderIp] = neighbor;

    if (!qTable.count(senderIp)) {
        const double initialQ = (1200.0 - distanceToBase(neighbor.position)) / 1000.0;
        qTable[senderIp] = initialQ * 2;
    }

    double reward = calculateReward(neighbor);
    if (senderIp == baseStationAddress)
        reward += successReward * 10;
    if (neighbor.advertisedNeighborCount >= densityThreshold)
        reward += densityReward;
    if (!neighbor.hasWayOut && senderIp != baseStationAddress)
        reward += timeoutPenalty;

    qTable[senderIp] = (1.0 - alpha) * qTable[senderIp]
                     + alpha * (reward + gamma * neighbor.maxQ);
    const size_t addressCount = hello->getSharedAddressesArraySize();
    const size_t valueCount = hello->getSharedQValuesArraySize();
    const size_t sharedCount = std::min(addressCount, valueCount);

    if (addressCount != valueCount) {
        EV_WARN << "MyQRoute: HELLO sharedAddresses/sharedQValues khac kich thuoc: "
                << addressCount << "/" << valueCount << endl;
    }

    for (size_t i = 0; i < sharedCount; ++i) {
        const inet::Ipv4Address sharedAddress = hello->getSharedAddresses(i);
        const double sharedQ = hello->getSharedQValues(i);
        if (sharedAddress.isUnspecified() || sharedQ >= 0.0) {
            continue;
        }

        const auto neighborIt = neighborTable.find(sharedAddress);
        if (neighborIt == neighborTable.end() || !isNeighborAlive(sharedAddress)) {
            continue;
        }
        const double localQ = qTable.count(sharedAddress)
                            ? qTable[sharedAddress] : 0.0;
        qTable[sharedAddress] =
            (1.0 - sharedQLearningRate) * localQ
            + sharedQLearningRate * sharedQ;

    }
    if (!isBaseStation && !delayedPackets.empty())
        reinjectQueuedDatagrams(baseStationAddress);
}

bool MyQRoute::computeHasWayOut() const
{
    if (isBaseStation)
        return true;

    if (neighborTable.count(baseStationAddress) && isNeighborAlive(baseStationAddress))
        return true;

    const double myDistance = distanceToBase(getPosition());
    for (const auto& item : neighborTable) {
        const NeighborInfo& neighbor = item.second;
        if (simTime() - neighbor.lastUpdateTime <= neighborTimeout && neighbor.hasWayOut && distanceToBase(neighbor.position) < myDistance)
            return true;
    }

    return false;
}

double MyQRoute::getMaximumQ() const
{
    double maximum = 0.0;
    bool found = false;

    for (const auto& item : neighborTable) {
        if (!isNeighborAlive(item.first))
            continue;

        const auto qIt = qTable.find(item.first);
        if (qIt == qTable.end())
            continue;

        if (!found || qIt->second > maximum) {
            maximum = qIt->second;
            found = true;
        }
    }

    return found ? maximum : 0.0;
}

void MyQRoute::updateHelloChunkLength(const inet::Ptr<Ql::QlHello>& hello) const
{
    const size_t sharedCount = std::min(
        hello->getSharedAddressesArraySize(),
        hello->getSharedQValuesArraySize());
    hello->setChunkLength(inet::B(72 + 12 * sharedCount));
}

void MyQRoute::addInterfaceRequest(inet::Packet *packet)
{
    if (wlanInterfaceId != -1)
        packet->addTagIfAbsent<inet::InterfaceReq>()->setInterfaceId(wlanInterfaceId);
}

MyQRoute::DataKey MyQRoute::makeDataKey(
    const inet::Ipv4Address& sourceAddress,
    uint32_t dataId) const
{
    DataKey key;
    key.sourceAddress = sourceAddress;
    key.dataId = dataId;
    return key;
}

uint32_t MyQRoute::allocateDataId()
{
    const uint32_t allocated = nextDataId++;
    if (nextDataId == 0)
        nextDataId = 1;
    return allocated == 0 ? allocateDataId() : allocated;
}

bool MyQRoute::createForwardRecord(
    const DataKey& key,
    const inet::Ipv4Address& previousHop)
{
    ForwardRecord record;
    record.previousHop = previousHop;
    record.receiveTime = simTime();

    const auto result = dataForwardTable.emplace(key, record);
    return result.second;
}

void MyQRoute::prepareDataForwarding(
    const DataKey& key,
    const inet::Ipv4Address& nextHop)
{
    auto it = dataForwardTable.find(key);

    if (it == dataForwardTable.end()) {
        ForwardRecord record;
        record.receiveTime = simTime();
        it = dataForwardTable.emplace(key, record).first;
    }
    it->second.nextHop = nextHop;
    it->second.sendTime = SIMTIME_ZERO;
    it->second.hasBeenForwarded = false;
    it->second.timeoutPenaltyApplied = false;
}

void MyQRoute::markDataTransmitted(const DataKey& key)
{
    auto it = dataForwardTable.find(key);
    if (it == dataForwardTable.end() || it->second.nextHop.isUnspecified())
        return;

    if (it->second.hasBeenForwarded)
        return;

    it->second.sendTime = simTime();
    it->second.hasBeenForwarded = true;
    it->second.timeoutPenaltyApplied = false;

    EV_DETAIL << "DATA TRANSMITTED " << key.sourceAddress << ":" << key.dataId
              << " previousHop=" << it->second.previousHop
              << " nextHop=" << it->second.nextHop
              << " sendTime=" << it->second.sendTime << endl;
}

void MyQRoute::eraseForwardRecordForDatagram(const inet::Packet *datagram)
{
    if (datagram == nullptr || !enableVisitedOption)
        return;

    const auto& ipv4Header = datagram->peekAtFront<inet::Ipv4Header>();
    if (ipv4Header == nullptr)
        return;

    const VisitedPath path = readVisitedPath(*ipv4Header);
    if (!path.present || !path.valid || path.dataId == 0)
        return;
    dataForwardTable.erase(
        makeDataKey(getEffectiveSourceAddress(*ipv4Header), path.dataId));
}

void MyQRoute::applyAckReward(const inet::Ipv4Address& nextHop)
{
    if (nextHop.isUnspecified())
        return;

    const double oldQ = qTable.count(nextHop) ? qTable[nextHop] : 0.0;
    qTable[nextHop] = oldQ + ackAlpha * successReward;

    EV_INFO << "ACK REWARD at " << myIpAddress
            << ": nextHop=" << nextHop
            << " oldQ=" << oldQ
            << " newQ=" << qTable[nextHop] << endl;
}

void MyQRoute::applyTimeoutPenalty(const inet::Ipv4Address& nextHop)
{
    if (nextHop.isUnspecified())
        return;

    const double oldQ = qTable.count(nextHop) ? qTable[nextHop] : 0.0;
    qTable[nextHop] = oldQ + ackAlpha * timeoutPenalty;


    EV_WARN << "ACK TIMEOUT PENALTY at " << myIpAddress
            << ": nextHop=" << nextHop
            << " oldQ=" << oldQ
            << " newQ=" << qTable[nextHop] << endl;
}

void MyQRoute::checkAckTimeouts()
{
    for (auto it = dataForwardTable.begin(); it != dataForwardTable.end(); ) {
        ForwardRecord& record = it->second;

        if (record.hasBeenForwarded &&
            !record.timeoutPenaltyApplied &&
            simTime() - record.sendTime >= ackTimeout)
        {
            applyTimeoutPenalty(record.nextHop);
            record.timeoutPenaltyApplied = true;
        }

        const simtime_t referenceTime =
            record.hasBeenForwarded ? record.sendTime : record.receiveTime;

        if (simTime() - referenceTime >= ackRecordLifetime)
            it = dataForwardTable.erase(it);
        else
            ++it;
    }
}

void MyQRoute::purgeDeliveredDataCache()
{
    for (auto it = deliveredDataCache.begin();
         it != deliveredDataCache.end(); )
    {
        if (simTime() - it->second >= ackRecordLifetime)
            it = deliveredDataCache.erase(it);
        else
            ++it;
    }
}

void MyQRoute::sendAck(
    const DataKey& key,
    const inet::Ipv4Address& destination)
{
    if (destination.isUnspecified())
        return;

    auto ack = inet::makeShared<Ql::QlAck>();
    ack->setSourceAddr(key.sourceAddress);
    ack->setDataId(key.dataId);
    ack->setChunkLength(inet::B(8));

    auto packet = new inet::Packet("QL_ACK");
    packet->insertAtBack(ack);
    addInterfaceRequest(packet);
    socket.sendTo(packet, destination, localPort);
}

void MyQRoute::createAckAtBase(
    const DataKey& key,
    const inet::Ipv4Address& previousHop)
{
    ForwardRecord record;
    record.previousHop = previousHop;
    record.receiveTime = simTime();
    dataForwardTable[key] = record;

    const auto it = dataForwardTable.find(key);
    if (it == dataForwardTable.end() ||
        it->second.previousHop.isUnspecified())
    {
        dataForwardTable.erase(key);
        return;
    }

    sendAck(key, it->second.previousHop);

    EV_INFO << "BS CREATE ACK " << key.sourceAddress << ":" << key.dataId
            << " to " << it->second.previousHop << endl;

    dataForwardTable.erase(it);
}

void MyQRoute::processAck(
    const inet::Ptr<const Ql::QlAck>& ack,
    const inet::Ipv4Address& senderIp)
{
    const DataKey key =
        makeDataKey(ack->getSourceAddr(), ack->getDataId());

    auto it = dataForwardTable.find(key);
    if (it == dataForwardTable.end()) {
        EV_WARN << "UNKNOWN ACK at " << myIpAddress
                << " key=" << key.sourceAddress << ":" << key.dataId
                << " sender=" << senderIp << endl;
        return;
    }

    ForwardRecord record = it->second;

    if (!record.hasBeenForwarded ||
        record.nextHop.isUnspecified() ||
        senderIp != record.nextHop)
    {
        EV_WARN << "INVALID ACK SENDER at " << myIpAddress
                << " key=" << key.sourceAddress << ":" << key.dataId
                << " expected=" << record.nextHop
                << " actual=" << senderIp << endl;
        return;
    }

    applyAckReward(record.nextHop);
    dataForwardTable.erase(it);

    if (record.previousHop.isUnspecified()) {
        EV_INFO << "ACK REACHED SOURCE " << key.sourceAddress
                << ":" << key.dataId << endl;
        return;
    }

    sendAck(key, record.previousHop);

    EV_INFO << "FORWARD ACK " << key.sourceAddress << ":" << key.dataId
            << " from " << senderIp
            << " to " << record.previousHop << endl;
}

double MyQRoute::calculateLET(const NeighborInfo& neighbor) const
{
    const inet::Coord relativePosition = neighbor.position - getPosition();
    const inet::Coord relativeVelocity = neighbor.velocity - getVelocity();

    const double a = relativeVelocity.sqrdist(inet::Coord::ZERO);
    const double b = 2.0 * (relativePosition.x * relativeVelocity.x +
                            relativePosition.y * relativeVelocity.y +
                            relativePosition.z * relativeVelocity.z);
    const double c = relativePosition.sqrdist(inet::Coord::ZERO) - radioRange * radioRange;

    if (a < 1e-12)
        return c <= 0 ? 100.0 : 0.0;

    const double delta = b * b - 4.0 * a * c;
    if (delta < 0)
        return 0.0;

    const double t1 = (-b + std::sqrt(delta)) / (2.0 * a);
    const double t2 = (-b - std::sqrt(delta)) / (2.0 * a);
    const double result = std::max(t1, t2);

    if (result < 0)
        return 0.0;
    return std::min(result, 100.0);
}

double MyQRoute::calculateReward(const NeighborInfo& neighbor) const
{
    const double letReward = std::min(calculateLET(neighbor) / 20.0, 1.0);
    const int actualMacQueueCapacity =
        getMacQueueCapacity();
    const double queueOccupancy =
        std::min(
            1.0,
            static_cast<double>(neighbor.queueLength) /
            actualMacQueueCapacity);

    const double queueReward =
        1.0 - queueOccupancy;

    const double myDistance = distanceToBase(getPosition());
    const double neighborDistance = distanceToBase(neighbor.position);
    const double distanceReward =
        (myDistance - neighborDistance) / radioRange;

    return letWeight * letReward
         + queueWeight * queueReward
         + distanceWeight * distanceReward;
}

bool MyQRoute::isNeighborAlive(const inet::Ipv4Address& address) const
{
    const auto it = neighborTable.find(address);
    return it != neighborTable.end() &&
           simTime() - it->second.lastUpdateTime <= neighborTimeout;
}

void MyQRoute::purgeNeighbors()
{
    const inet::Coord myPosition = getPosition();
    bool removedCurrentNextHop = false;

    for (auto it = neighborTable.begin(); it != neighborTable.end(); ) {
        const simtime_t age = simTime() - it->second.lastUpdateTime;
        const inet::Coord predicted = it->second.position + it->second.velocity * age.dbl();
        const double predictedDistance = predicted.distance(myPosition);

        if (age > neighborTimeout || predictedDistance > radioRange * 1.10) {
            if (it->first == currentNextHop)
                removedCurrentNextHop = true;
            qTable.erase(it->first);
            it = neighborTable.erase(it);
        }
        else
            ++it;
    }
    if (removedCurrentNextHop)
        invalidateRouteToBase("current next hop expired");
}

bool MyQRoute::containsAddress(const std::vector<inet::Ipv4Address>& addresses,
                               const inet::Ipv4Address& address) const
{
    return std::find(addresses.begin(), addresses.end(), address) != addresses.end();
}

inet::Ipv4Address MyQRoute::selectNextHop(
    const std::vector<inet::Ipv4Address>& visitedAddresses)
{
    purgeNeighbors();

    if (neighborTable.count(baseStationAddress) &&
        isNeighborAlive(baseStationAddress) &&
        !containsAddress(visitedAddresses, baseStationAddress))
        return baseStationAddress;

    const double myDistance = distanceToBase(getPosition());
    std::vector<inet::Ipv4Address> candidates;
    for (const auto& item : neighborTable) {
        const inet::Ipv4Address& address = item.first;
        const NeighborInfo& neighbor = item.second;
        if (!containsAddress(visitedAddresses, address) &&
            neighbor.hasWayOut &&
            distanceToBase(neighbor.position) < myDistance)
            candidates.push_back(address);
    }

    if (candidates.empty()) {
        for (const auto& item : neighborTable) {
            if (!containsAddress(visitedAddresses, item.first) &&
                distanceToBase(item.second.position) < myDistance)
                candidates.push_back(item.first);
        }
    }
    if (candidates.empty()) {
        for (const auto& item : neighborTable) {
            if (!containsAddress(visitedAddresses, item.first))
                candidates.push_back(item.first);
        }
    }

    if (candidates.empty())
        return inet::Ipv4Address::UNSPECIFIED_ADDRESS;
    if (uniform(0, 1) < epsilon) {
        const int index = intuniform(0, static_cast<int>(candidates.size()) - 1);
        return candidates[index];
    }

    inet::Ipv4Address bestHop = inet::Ipv4Address::UNSPECIFIED_ADDRESS;
    double bestQ = -DBL_MAX;

    for (const auto& candidate : candidates) {
        const double q = qTable.count(candidate) ? qTable.at(candidate) : 0;
        if (q > bestQ) {
            bestQ = q;
            bestHop = candidate;
        }
    }

    return bestHop;
}

inet::Ipv4Route *MyQRoute::findOwnRouteToBase() const
{
    for (int i = 0; i < routingTable->getNumRoutes(); ++i) {
        inet::Ipv4Route *route = routingTable->getRoute(i);
        if (route->getSource() == this &&
            route->getDestination() == baseStationAddress &&
            route->getNetmask() == inet::Ipv4Address::ALLONES_ADDRESS)
            return route;
    }
    return nullptr;
}

void MyQRoute::installOrUpdateRouteToBase(const inet::Ipv4Address& nextHop)
{
    if (nextHop.isUnspecified())
        return;

    inet::Ipv4Route *route = findOwnRouteToBase();

    if (route == nullptr) {
        route = new inet::Ipv4Route();
        route->setDestination(baseStationAddress);
        route->setNetmask(inet::Ipv4Address::ALLONES_ADDRESS);
        route->setInterface(wlanInterface);
        route->setSourceType(inet::IRoute::AODV);
        route->setSource(this);
        routingTable->addRoute(route);
    }

    route->setGateway(nextHop);
    route->setMetric(1);

    routeActive = true;
    currentNextHop = nextHop;
}

void MyQRoute::invalidateRouteToBase(const char *reason)
{
    inet::Ipv4Route *route = findOwnRouteToBase();
    if (route != nullptr)
        routingTable->deleteRoute(route);

    if (routeActive)
        EV_WARN << "MyQRoute invalidate route at " << myIpAddress
                << ": " << reason << endl;

    routeActive = false;
    currentNextHop = inet::Ipv4Address::UNSPECIFIED_ADDRESS;
}

inet::INetfilter::IHook::Result MyQRoute::ensureRouteForDatagram(inet::Packet *datagram)
{
    const auto& ipv4Header = datagram->peekAtFront<inet::Ipv4Header>();
    if (ipv4Header == nullptr)
        return ACCEPT;

    const inet::Ipv4Address destination = ipv4Header->getDestAddress();

    if (destination != baseStationAddress ||
        destination == myIpAddress ||
        destination == broadcastAddress ||
        destination.isMulticast())
        return ACCEPT;

    VisitedPath path;
    if (enableVisitedOption) {
        path = readVisitedPath(*ipv4Header);

        if (!path.present || !path.valid || path.dataId == 0) {
            EV_WARN << "DROP DATA khong co option hop le tai " << myIpAddress << endl;
            eraseForwardRecordForDatagram(datagram);
            return DROP;
        }
    }

    const inet::Ipv4Address nextHop = selectNextHop(path.addresses);
    if (!nextHop.isUnspecified()) {
        installOrUpdateRouteToBase(nextHop);

        if (enableVisitedOption) {
            const DataKey key =
                makeDataKey(getEffectiveSourceAddress(*ipv4Header), path.dataId);
            prepareDataForwarding(key, nextHop);
        }

        return ACCEPT;
    }

    if (!queueDatagram(datagram, destination)) {
        eraseForwardRecordForDatagram(datagram);
        return DROP;
    }

    return QUEUE;
}

bool MyQRoute::queueDatagram(inet::Packet *datagram,
                             const inet::Ipv4Address& destination)
{
    if (static_cast<int>(delayedPackets.size()) >= maxPendingPackets) {
        EV_WARN << "MyQRoute queue full at " << myIpAddress << endl;
        return false;
    }

    delayedPackets.insert({destination, {datagram, simTime()}});

    EV_DETAIL << "QUEUE original UdpBasicApp IPv4 datagram at "
              << myIpAddress << " destination=" << destination << endl;
    return true;
}

void MyQRoute::reinjectQueuedDatagrams(const inet::Ipv4Address& destination)
{
    auto first = delayedPackets.lower_bound(destination);
    auto last = delayedPackets.upper_bound(destination);

    for (auto it = first; it != last; ) {
        inet::Packet *packet = it->second.packet;
        const auto& ipv4Header = packet->peekAtFront<inet::Ipv4Header>();

        VisitedPath path;
        if (enableVisitedOption && ipv4Header != nullptr)
            path = readVisitedPath(*ipv4Header);

        if (enableVisitedOption &&
            (!path.present || !path.valid || path.dataId == 0))
        {
            eraseForwardRecordForDatagram(packet);
            networkProtocol->dropQueuedDatagram(packet);
            it = delayedPackets.erase(it);
            continue;
        }

        const inet::Ipv4Address nextHop = selectNextHop(path.addresses);
        if (nextHop.isUnspecified()) {
            ++it;
            continue;
        }

        installOrUpdateRouteToBase(nextHop);

        if (enableVisitedOption && ipv4Header != nullptr) {
            const DataKey key =
                makeDataKey(getEffectiveSourceAddress(*ipv4Header), path.dataId);
            prepareDataForwarding(key, nextHop);
        }

        it = delayedPackets.erase(it);
        networkProtocol->reinjectQueuedDatagram(packet);
    }
}

void MyQRoute::purgeQueuedDatagrams()
{
    for (auto it = delayedPackets.begin(); it != delayedPackets.end(); ) {
        if (simTime() - it->second.enqueueTime > packetQueueTimeout) {
            eraseForwardRecordForDatagram(it->second.packet);
            networkProtocol->dropQueuedDatagram(it->second.packet);
            it = delayedPackets.erase(it);
        }
        else
            ++it;
    }
}

void MyQRoute::dropAllQueuedDatagrams()
{
    if (networkProtocol != nullptr) {
        for (const auto& item : delayedPackets) {
            eraseForwardRecordForDatagram(item.second.packet);
            networkProtocol->dropQueuedDatagram(item.second.packet);
        }
    }
    delayedPackets.clear();
}

std::vector<uint8_t> MyQRoute::readOptionBytes(const inet::TlvOptionBase& option) const
{
    std::vector<uint8_t> bytes;

    if (const auto *unknownOption = dynamic_cast<const inet::Ipv4OptionUnknown *>(&option)) {
        bytes.reserve(unknownOption->getBytesArraySize());
        for (size_t i = 0; i < unknownOption->getBytesArraySize(); ++i)
            bytes.push_back(unknownOption->getBytes(i));
        return bytes;
    }

    if (const auto *rawOption = dynamic_cast<const inet::TlvOptionRaw *>(&option)) {
        bytes.reserve(rawOption->getBytesArraySize());
        for (size_t i = 0; i < rawOption->getBytesArraySize(); ++i)
            bytes.push_back(static_cast<uint8_t>(
                static_cast<unsigned char>(rawOption->getBytes(i))));
        return bytes;
    }

    return bytes;
}

void MyQRoute::writeOptionBytes(inet::TlvOptionBase& option,
                                const std::vector<uint8_t>& bytes) const
{
    if (auto *unknownOption = dynamic_cast<inet::Ipv4OptionUnknown *>(&option)) {
        unknownOption->setBytesArraySize(bytes.size());
        for (size_t i = 0; i < bytes.size(); ++i)
            unknownOption->setBytes(i, bytes[i]);
        unknownOption->setLength(static_cast<short>(2 + bytes.size()));
        return;
    }

    if (auto *rawOption = dynamic_cast<inet::TlvOptionRaw *>(&option)) {
        rawOption->setBytesArraySize(bytes.size());
        for (size_t i = 0; i < bytes.size(); ++i)
            rawOption->setBytes(i, static_cast<char>(bytes[i]));
        rawOption->setLength(static_cast<short>(2 + bytes.size()));
        return;
    }

    throw cRuntimeError("MyQRoute: kieu IPv4 option khong duoc ho tro: %s",
                        option.getClassName());
}

MyQRoute::VisitedPath MyQRoute::readVisitedPath(
    const inet::Ipv4Header& ipv4Header) const
{
    VisitedPath result;

    const inet::TlvOptionBase *option =
        ipv4Header.findOptionByType(visitedOptionType);
    if (option == nullptr)
        return result;

    result.present = true;
    const std::vector<uint8_t> bytes = readOptionBytes(*option);

    if (bytes.size() < 6 || bytes[0] != 2)
        return result;

    const uint8_t countByte = bytes[1];
    result.overflow = (countByte & 0x80) != 0;
    const size_t addressCount = countByte & 0x7F;

    result.dataId =
        (static_cast<uint32_t>(bytes[2]) << 24) |
        (static_cast<uint32_t>(bytes[3]) << 16) |
        (static_cast<uint32_t>(bytes[4]) << 8) |
        static_cast<uint32_t>(bytes[5]);

    if (result.dataId == 0 ||
        addressCount > static_cast<size_t>(maxVisitedAddresses) ||
        bytes.size() != 6 + addressCount * 4)
        return result;

    result.addresses.reserve(addressCount);
    for (size_t i = 0; i < addressCount; ++i) {
        const size_t offset = 6 + i * 4;
        const uint32_t rawAddress =
            (static_cast<uint32_t>(bytes[offset]) << 24) |
            (static_cast<uint32_t>(bytes[offset + 1]) << 16) |
            (static_cast<uint32_t>(bytes[offset + 2]) << 8) |
            static_cast<uint32_t>(bytes[offset + 3]);
        result.addresses.emplace_back(rawAddress);
    }

    result.valid = true;
    return result;
}

int MyQRoute::calculateMaximumVisitedAddresses(
    const inet::Ipv4Header& ipv4Header) const
{
    int otherOptionBytes = 0;

    for (unsigned int i = 0; i < ipv4Header.getOptionArraySize(); ++i) {
        const inet::TlvOptionBase& option = ipv4Header.getOption(i);
        if (option.getType() != visitedOptionType)
            otherOptionBytes += option.getLength();
    }

    const int maximumOptionBytes =
        (inet::IPv4_MAX_HEADER_LENGTH - inet::IPv4_MIN_HEADER_LENGTH).get();
    const int availableBytes = maximumOptionBytes - otherOptionBytes;

    if (availableBytes < 12)
        return 0;

    return std::min(maxVisitedAddresses, (availableBytes - 8) / 4);
}

bool MyQRoute::appendVisitedAddress(
    inet::Packet *datagram,
    const inet::Ipv4Address& address,
    uint32_t dataIdIfAbsent)
{
    auto ipv4Header = datagram->removeAtFront<inet::Ipv4Header>();
    if (ipv4Header == nullptr)
        return false;

    VisitedPath path = readVisitedPath(*ipv4Header);

    if (!path.present) {
        if (dataIdIfAbsent == 0) {
            datagram->insertAtFront(ipv4Header);
            return false;
        }

        path.present = true;
        path.valid = true;
        path.dataId = dataIdIfAbsent;
    }
    else if (!path.valid) {
        datagram->insertAtFront(ipv4Header);
        return false;
    }

    if (dataIdIfAbsent != 0 && path.dataId != dataIdIfAbsent) {
        datagram->insertAtFront(ipv4Header);
        return false;
    }

    if (containsAddress(path.addresses, address)) {
        datagram->insertAtFront(ipv4Header);
        return true;
    }

    const int maximumAddresses =
        calculateMaximumVisitedAddresses(*ipv4Header);

    if (maximumAddresses <= 0) {
        datagram->insertAtFront(ipv4Header);
        return false;
    }

    while (static_cast<int>(path.addresses.size()) >= maximumAddresses) {
        path.addresses.erase(path.addresses.begin());
        path.overflow = true;
    }

    path.addresses.push_back(address);

    std::vector<uint8_t> bytes;
    bytes.reserve(6 + path.addresses.size() * 4);
    bytes.push_back(2);

    uint8_t countByte =
        static_cast<uint8_t>(path.addresses.size());
    if (path.overflow)
        countByte |= 0x80;
    bytes.push_back(countByte);

    bytes.push_back(static_cast<uint8_t>((path.dataId >> 24) & 0xFF));
    bytes.push_back(static_cast<uint8_t>((path.dataId >> 16) & 0xFF));
    bytes.push_back(static_cast<uint8_t>((path.dataId >> 8) & 0xFF));
    bytes.push_back(static_cast<uint8_t>(path.dataId & 0xFF));

    for (const auto& visitedAddress : path.addresses) {
        const uint32_t rawAddress = visitedAddress.getInt();
        bytes.push_back(static_cast<uint8_t>((rawAddress >> 24) & 0xFF));
        bytes.push_back(static_cast<uint8_t>((rawAddress >> 16) & 0xFF));
        bytes.push_back(static_cast<uint8_t>((rawAddress >> 8) & 0xFF));
        bytes.push_back(static_cast<uint8_t>(rawAddress & 0xFF));
    }

    inet::TlvOptionBase *option =
        ipv4Header->findMutableOptionByType(visitedOptionType);

    if (option == nullptr) {
        auto *newOption = new inet::Ipv4OptionUnknown();
        newOption->setType(visitedOptionType);
        ipv4Header->addOption(newOption);
        option = newOption;
    }

    const inet::B oldHeaderLength = ipv4Header->getHeaderLength();
    const inet::B oldTotalLength = ipv4Header->getTotalLengthField();

    writeOptionBytes(*option, bytes);

    const inet::B newHeaderLength =
        ipv4Header->calculateHeaderByteLength();

    if (newHeaderLength > inet::IPv4_MAX_HEADER_LENGTH) {
        datagram->insertAtFront(ipv4Header);
        throw cRuntimeError("MyQRoute: IPv4 header vuot qua 60 byte");
    }

    ipv4Header->setHeaderLength(newHeaderLength);
    ipv4Header->setChunkLength(newHeaderLength);
    ipv4Header->setTotalLengthField(
        oldTotalLength + (newHeaderLength - oldHeaderLength));

    datagram->insertAtFront(ipv4Header);
    return true;
}

void MyQRoute::logVisitedPath(
    const inet::Ipv4Header& ipv4Header) const
{
    const VisitedPath path = readVisitedPath(ipv4Header);

    if (!path.present) {
        EV_INFO << "VisitedPath: none" << endl;
        return;
    }

    if (!path.valid) {
        EV_WARN << "VisitedPath: malformed" << endl;
        return;
    }

    EV_INFO << "VisitedPath dataId=" << path.dataId << ": ";

    for (size_t i = 0; i < path.addresses.size(); ++i) {
        if (i != 0)
            EV_INFO << " -> ";
        EV_INFO << path.addresses[i];
    }

    if (path.overflow)
        EV_INFO << " [SLIDING_WINDOW]";

    EV_INFO << endl;
}

inet::INetfilter::IHook::Result MyQRoute::datagramLocalOutHook(
    inet::Packet *datagram)
{
    Enter_Method_Silent();

    if (isOwnProtocolPacket(datagram))
        return ACCEPT;

    const auto& ipv4Header =
        datagram->peekAtFront<inet::Ipv4Header>();
    if (ipv4Header == nullptr)
        return ACCEPT;

    const inet::Ipv4Address destination =
        ipv4Header->getDestAddress();

    if (isBaseStation ||
        destination != baseStationAddress ||
        destination == myIpAddress ||
        destination == broadcastAddress ||
        destination.isMulticast())
        return ACCEPT;

    if (!enableVisitedOption)
        return ensureRouteForDatagram(datagram);

    const VisitedPath oldPath = readVisitedPath(*ipv4Header);
    if (oldPath.present && !oldPath.valid) {
        return DROP;
    }

    const uint32_t dataId =
        oldPath.present ? oldPath.dataId : allocateDataId();

    if (!appendVisitedAddress(datagram, myIpAddress, dataId)) {
        return DROP;
    }

    const auto& updatedHeader =
        datagram->peekAtFront<inet::Ipv4Header>();
    const VisitedPath updatedPath =
        readVisitedPath(*updatedHeader);

    if (!updatedPath.valid || updatedPath.dataId == 0) {
        return DROP;
    }

    const inet::Ipv4Address sourceAddress =
        updatedHeader->getSrcAddress().isUnspecified()
            ? myIpAddress
            : updatedHeader->getSrcAddress();

    const DataKey key =
        makeDataKey(sourceAddress, updatedPath.dataId);

    if (!createForwardRecord(
            key, inet::Ipv4Address::UNSPECIFIED_ADDRESS))
    {
        EV_WARN << "DROP duplicate local DATA "
                << key.sourceAddress << ":" << key.dataId << endl;
        return DROP;
    }

    return ensureRouteForDatagram(datagram);
}

inet::INetfilter::IHook::Result MyQRoute::datagramPreRoutingHook(
    inet::Packet *datagram)
{
    Enter_Method_Silent();

    const auto& ipv4Header =
        datagram->peekAtFront<inet::Ipv4Header>();
    if (ipv4Header == nullptr)
        return ACCEPT;

    const inet::Ipv4Address destination =
        ipv4Header->getDestAddress();

    if (destination != baseStationAddress)
        return ACCEPT;

    if (!enableVisitedOption)
        return routingTable->isLocalAddress(destination)
            ? ACCEPT
            : ensureRouteForDatagram(datagram);

    const VisitedPath path = readVisitedPath(*ipv4Header);

    if (!path.present || !path.valid ||
        path.dataId == 0 || path.addresses.empty())
    {
        EV_WARN << "DROP malformed DATA option at "
                << myIpAddress << endl;
        return DROP;
    }

    if (routingTable->isLocalAddress(destination))
        return ACCEPT;

    const DataKey key =
        makeDataKey(ipv4Header->getSrcAddress(), path.dataId);

    if (containsAddress(path.addresses, myIpAddress) ||
        dataForwardTable.count(key) != 0)
    {
        bubble("ROUTING LOOP");
        EV_WARN << "DROP loop/duplicate DATA at " << myIpAddress
                << " key=" << key.sourceAddress
                << ":" << key.dataId << endl;
        return DROP;
    }

    const inet::Ipv4Address previousHop =
        path.addresses.back();

    if (!createForwardRecord(key, previousHop)) {
        return DROP;
    }

    if (!appendVisitedAddress(datagram, myIpAddress)) {
        dataForwardTable.erase(key);
        return DROP;
    }

    return ensureRouteForDatagram(datagram);
}

inet::INetfilter::IHook::Result MyQRoute::datagramPostRoutingHook(
    inet::Packet *datagram)
{
    Enter_Method_Silent();

    if (isOwnProtocolPacket(datagram) || !enableVisitedOption)
        return ACCEPT;

    const auto& ipv4Header = datagram->peekAtFront<inet::Ipv4Header>();
    if (ipv4Header == nullptr ||
        ipv4Header->getDestAddress() != baseStationAddress)
        return ACCEPT;

    const VisitedPath path = readVisitedPath(*ipv4Header);
    if (!path.present || !path.valid || path.dataId == 0)
        return ACCEPT;
    const DataKey key =
        makeDataKey(getEffectiveSourceAddress(*ipv4Header), path.dataId);
    markDataTransmitted(key);
    return ACCEPT;
}

inet::INetfilter::IHook::Result MyQRoute::datagramForwardHook(inet::Packet *datagram)
{
    Enter_Method_Silent();
    return ACCEPT;
}

inet::INetfilter::IHook::Result MyQRoute::datagramLocalInHook(
    inet::Packet *datagram)
{
    Enter_Method_Silent();

    if (!isBaseStation)
        return ACCEPT;

    const auto& ipv4Header =
        datagram->peekAtFront<inet::Ipv4Header>();

    if (ipv4Header == nullptr ||
        ipv4Header->getDestAddress() != baseStationAddress)
        return ACCEPT;

    if (!enableVisitedOption)
        return ACCEPT;

    const VisitedPath path = readVisitedPath(*ipv4Header);

    if (!path.present || !path.valid ||
        path.dataId == 0 || path.addresses.empty())
    {
        return DROP;
    }

    const DataKey key =
        makeDataKey(ipv4Header->getSrcAddress(), path.dataId);

    const inet::Ipv4Address previousHop =
        path.addresses.back();

    const auto deliveredIt = deliveredDataCache.find(key);
    if (deliveredIt != deliveredDataCache.end()) {
        deliveredIt->second = simTime();
        createAckAtBase(key, previousHop);
        return DROP;
    }

    deliveredDataCache[key] = simTime();

    logVisitedPath(*ipv4Header);

    createAckAtBase(key, previousHop);

    return ACCEPT;
}

void MyQRoute::socketDataArrived(
    inet::UdpSocket *socket,
    inet::Packet *packet)
{
    const auto l3 = packet->findTag<inet::L3AddressInd>();
    if (l3 == nullptr) {
        delete packet;
        return;
    }

    const inet::Ipv4Address senderIp =
        l3->getSrcAddress().toIpv4();

    if (std::strcmp(packet->getName(), "QL_HELLO") == 0 &&
        packet->hasAtFront<Ql::QlHello>())
    {
        const auto& hello =
            packet->peekAtFront<Ql::QlHello>();
        processHello(hello, senderIp);
    }
    else if (std::strcmp(packet->getName(), "QL_ACK") == 0 &&
             packet->hasAtFront<Ql::QlAck>())
    {
        const auto& ack =
            packet->peekAtFront<Ql::QlAck>();
        processAck(ack, senderIp);
    }

    delete packet;
}

void MyQRoute::socketErrorArrived(inet::UdpSocket *socket,
                                  inet::Indication *indication)
{
    EV_WARN << "MyQRoute ignores UDP indication " << indication->getName() << endl;
    delete indication;
}

void MyQRoute::finish()
{
    dropAllQueuedDatagrams();

    inet::Ipv4Route *route = findOwnRouteToBase();
    if (route != nullptr)
        routingTable->deleteRoute(route);

    neighborTable.clear();
    qTable.clear();
    dataForwardTable.clear();
    deliveredDataCache.clear();

    routeActive = false;
    currentNextHop =
        inet::Ipv4Address::UNSPECIFIED_ADDRESS;
}

