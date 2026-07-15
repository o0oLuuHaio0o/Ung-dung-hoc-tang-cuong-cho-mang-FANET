import inet.networklayer.configurator.ipv4.Ipv4NetworkConfigurator;
import inet.node.inet.AdhocHost;
import inet.physicallayer.wireless.common.contract.packetlevel.IRadioMedium;
import inet.visualizer.contract.IIntegratedVisualizer;

network Network
{
    parameters:
        int SoLuongNode = default(25);
        @display("bgb=500,500,white;bgi=background/DiaHinh;bgf=fit");

    submodules:
        visualizer: <default("IntegratedVisualizer")> like IIntegratedVisualizer {
            @display("p=270,50");
        }
        radioMedium: <default("Ieee80211ScalarRadioMedium")> like IRadioMedium {
            @display("p=70,50");
        }

        configurator: Ipv4NetworkConfigurator {
            parameters:
                addStaticRoutes = false;
                addDefaultRoutes = false;
                addSubnetRoutes = false;
                config = xml(
                    "<config>"
                    + "<interface hosts='bs' names='wlan0' address='10.0.0.1' netmask='255.255.255.0'/>"
                    + "<interface hosts='node[*]' names='wlan0' address='10.0.0.x' netmask='255.255.255.0'/>"
                    + "</config>");
            @display("p=170,50");
        }

        bs: AdhocHost {
            parameters:
                @display("i=device/Base;p=0,250");
        }

        node[SoLuongNode]: AdhocHost {
            parameters:
                @display("i=device/flycam");
        }
}
