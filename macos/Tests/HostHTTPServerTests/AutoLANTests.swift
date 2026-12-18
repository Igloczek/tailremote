import XCTest
@testable import TailRemote

final class AutoLANTests: XCTestCase {
    private func viewer(_ endpoint: String) throws -> TSAccess.Node {
        try XCTUnwrap(TSAccess.Node(dictionary: [
            "ID": "test", "DNSName": "viewer.example.", "OS": "linux",
            "Online": true, "CurAddr": endpoint,
        ]))
    }

    private func nic(_ name: String, _ address: String, mask: UInt32 = 0xffffff00) -> DirectNetworkInterface {
        DirectNetworkInterface(name: name, address: address, label: "", netmask: mask)
    }

    func testOnlyPrivatePhysicalIPv4ForKnownPeer() throws {
        XCTAssertTrue(DirectNetwork.autoLANAddresses(for: nil) {
            XCTFail("No network enumeration before Tailscale identifies a viewer")
            return []
        }.isEmpty)
        let addresses = DirectNetwork.autoLANAddresses(for: try viewer("")) {
            [nic("en0", "10.1.1.1"), nic("en1", "172.16.0.1"), nic("en12", "192.168.3.4"),
             nic("en2", "172.32.0.1"), nic("en3", "100.64.0.1"), nic("en4", "203.0.113.1"),
             nic("en5", "fd00::1"), nic("bridge0", "192.168.1.1"), nic("utun4", "10.1.2.3")]
        }
        XCTAssertEqual(addresses, ["10.1.1.1", "172.16.0.1", "192.168.3.4"])
    }

    func testTailscaleCurrentEndpointIsOnlyAnOrderingHint() throws {
        let interfaces = [nic("en0", "10.0.0.5"), nic("en1", "192.168.2.1", mask: 0xfffffe00)]
        XCTAssertEqual(DirectNetwork.autoLANAddresses(for: try viewer("192.168.3.18:41641")) { interfaces },
                       ["192.168.2.1", "10.0.0.5"])
        XCTAssertEqual(DirectNetwork.autoLANAddresses(for: try viewer("[2001:db8::1]:41641")) { interfaces },
                       ["10.0.0.5", "192.168.2.1"])
    }

    func testDirectNetworkDoesNotMixCandidateModes() {
        let options = MediaTransportOfferOptions(sdp: "", fps: 60, hostIPs: ["10.0.0.1"],
                                                 physicalLANIPs: ["192.168.2.1"], direct: true)
        XCTAssertTrue(options.lanIPs.isEmpty)
    }
}
