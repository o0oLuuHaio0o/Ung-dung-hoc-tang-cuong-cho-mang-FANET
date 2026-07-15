import inet.applications.contract.IApp;

simple MyQRoute like IApp
{
    parameters:
        bool isBaseStation = default(false);
        string baseStationAddress = default("10.0.0.1");
        string broadcastAddress = default("10.0.0.255");
        int localPort = default(654);
        double helloInterval @unit(s) = default(1s);
        double maxJitter @unit(s) = default(50ms);
        double neighborTimeout @unit(s) = default(3s);
        double maintenanceInterval @unit(s) = default(100ms);
        double packetQueueTimeout @unit(s) = default(3s);
        double ackTimeout @unit(s) = default(1s);
        double ackRecordLifetime @unit(s) = default(3s);

        double radioRange @unit(m) = default(200m);
        int queueCapacity = default(50);
        int maxPendingPackets = default(100);

        double alpha = default(0.5);
        double gamma = default(0.8);
        double ackAlpha = default(0.4);

        double epsilon = default(0.1);
        double successReward = default(1.0);
        double timeoutPenalty = default(-1.5);

        double letWeight = default(0.4);
        double queueWeight = default(0.2);
        double distanceWeight = default(0.4);
        double densityReward = default(0.3);
        int densityThreshold = default(3);

        double sharedQLearningRate = default(0.4);

        double baseX @unit(m) = default(0m);
        double baseY @unit(m) = default(250m);
        double baseZ @unit(m) = default(0m);

        bool enableVisitedOption = default(true);
        bool dropOnVisitedOverflow = default(false);

        int visitedOptionType = default(158);
        int maxVisitedAddresses = default(8);

        string interface = default("wlan0");
        string routingTableModule = default("^.ipv4.routingTable");
        string interfaceTableModule = default("^.interfaceTable");
        string networkProtocolModule = default("^.ipv4.ip");
        string mobilityModule = default("^.mobility");
       
        @display("i=block/routing");

    gates:
        input socketIn;
        output socketOut;
}
