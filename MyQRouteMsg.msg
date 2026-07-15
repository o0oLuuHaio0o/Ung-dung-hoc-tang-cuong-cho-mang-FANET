import inet.common.INETDefs;
import inet.common.packet.chunk.Chunk;
import inet.networklayer.contract.ipv4.Ipv4Address;

namespace Ql;
class QlHello extends inet::FieldsChunk
{
    inet::Ipv4Address sourceAddr;

    double posX;
    double posY;
    double posZ;

    double vecX;
    double vecY;
    double vecZ;

    int queueLength;

    double maxQ;

    int neighborCount;

    inet::Ipv4Address sharedAddresses[];
    double sharedQValues[];

    bool hasWayOut = false;
}
class QlAck extends inet::FieldsChunk
{
    inet::Ipv4Address sourceAddr;
    unsigned int dataId;
}
