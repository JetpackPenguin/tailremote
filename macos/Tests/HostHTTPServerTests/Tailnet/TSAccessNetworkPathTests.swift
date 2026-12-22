import Foundation
import XCTest
@testable import TailRemote

final class TSAccessNetworkPathTests: XCTestCase {
    private func makeNode(json: String) throws -> TSAccess.Node {
        let obj = try XCTUnwrap(JSONSerialization.jsonObject(with: Data(json.utf8)) as? [String: Any])
        return try XCTUnwrap(TSAccess.Node(dictionary: obj))
    }

    func testNetworkPathPrecedenceDirectOverPeerRelayAndDerp() throws {
        let directNode = try makeNode(json: """
        {
          "ID": "n1",
          "DNSName": "host.tailnet.ts.net.",
          "OS": "macOS",
          "Online": true,
          "Active": true,
          "CurAddr": "192.168.1.20:41641",
          "PeerRelay": "198.51.100.10:41641:vni:42",
          "Relay": "tok"
        }
        """)
        XCTAssertEqual(directNode.networkPath, "direct")
        XCTAssertEqual(directNode.activeNetworkPath, "direct")
    }

    func testNetworkPathClassifiesPeerRelayIpv4AndIpv6WithoutExposingEndpoint() throws {
        let ipv4Relay = try makeNode(json: """
        {
          "ID": "n2",
          "DNSName": "peer4.tailnet.ts.net.",
          "OS": "macOS",
          "Online": true,
          "Active": false,
          "CurAddr": "",
          "PeerRelay": "198.51.100.10:41641:vni:42",
          "Relay": "tok"
        }
        """)
        XCTAssertEqual(ipv4Relay.networkPath, "peer-relay")
        XCTAssertEqual(ipv4Relay.activeNetworkPath, "peer-relay")

        let ipv6Relay = try makeNode(json: """
        {
          "ID": "n3",
          "DNSName": "peer6.tailnet.ts.net.",
          "OS": "linux",
          "Online": true,
          "Active": true,
          "CurAddr": "   ",
          "PeerRelay": "[2001:db8::1]:41641:vni:7",
          "Relay": "sfo"
        }
        """)
        XCTAssertEqual(ipv6Relay.networkPath, "peer-relay")
        XCTAssertEqual(ipv6Relay.activeNetworkPath, "peer-relay")
    }

    func testNetworkPathFallsBackToDerpAndNil() throws {
        let inactiveDerp = try makeNode(json: """
        {
          "ID": "n4",
          "DNSName": "derp.tailnet.ts.net.",
          "OS": "windows",
          "Online": true,
          "Active": false,
          "CurAddr": "",
          "PeerRelay": "   ",
          "Relay": "tok"
        }
        """)
        XCTAssertEqual(inactiveDerp.networkPath, "relay:tok")
        XCTAssertNil(inactiveDerp.activeNetworkPath)

        let activeDerp = try makeNode(json: """
        {
          "ID": "n5",
          "DNSName": "derp2.tailnet.ts.net.",
          "OS": "windows",
          "Online": true,
          "Active": true,
          "CurAddr": "",
          "Relay": "tok"
        }
        """)
        XCTAssertEqual(activeDerp.networkPath, "relay:tok")
        XCTAssertEqual(activeDerp.activeNetworkPath, "relay:tok")

        let emptyNode = try makeNode(json: """
        {
          "ID": "n6",
          "DNSName": "empty.tailnet.ts.net.",
          "OS": "macOS",
          "Online": true,
          "Active": true,
          "CurAddr": "",
          "PeerRelay": "",
          "Relay": "  "
        }
        """)
        XCTAssertNil(emptyNode.networkPath)
        XCTAssertNil(emptyNode.activeNetworkPath)
    }
}
