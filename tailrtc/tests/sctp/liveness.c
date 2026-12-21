#include "support.h"

void test_sctp_input_loss_reorder_soak(void)
{
    sctp_ep_t srv;
    sctp_ep_init(&srv, 0);
    uint64_t now = 10000u;
    uint32_t vtag = 0u;
    uint32_t tsn = 0xffffff00u;
    handshake_synthetic_peer(srv.sctp, srv.wire, 0x108108u, tsn, now, &vtag, NULL, 1);
    uint8_t pkt[128];
    uint8_t input[5] = {5u, 0u, 0u, 1u, 'A'};
    uint8_t mouse[10] = {1u};
    uint16_t ssn = 0u;
    for (unsigned round = 0u; round < 100000u; round++) {
        /* Missing unordered TSN, two reordered reliable keys, then a mouse move. */
        size_t len = build_data_pkt(pkt, sizeof(pkt), vtag, tsn + 2u,
                                   0u, (uint16_t)(ssn + 1u), 53u, 3u, input, sizeof(input));
        CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == 0);
        CHECK(srv.ctx->msg_count == (int)(round * 3u));
        len = build_data_pkt(pkt, sizeof(pkt), vtag, tsn + 1u,
                             0u, ssn, 53u, 3u, input, sizeof(input));
        CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == 0);
        CHECK(srv.ctx->msg_count == (int)(round * 3u + 2u));
        len = build_data_pkt(pkt, sizeof(pkt), vtag, tsn + 3u,
                             2u, 0u, 53u, 7u, mouse, sizeof(mouse));
        CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == 0);
        CHECK(srv.ctx->msg_count == (int)(round * 3u + 3u));
        /* Browser abandons the lost mouse packet with FORWARD-TSN. */
        uint8_t forward[8] = {192u, 0u, 0u, 8u};
        put_be32(forward + 4u, tsn);
        len = build_raw_sctp_pkt(pkt, sizeof(pkt), vtag, forward, sizeof(forward));
        CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == 0);
        CHECK(srv.ctx->msg_count == (int)(round * 3u + 3u));
        CHECK(get_be32(srv.wire->pkts[(srv.wire->head - 1u) % WIRE_CAP].data + 16u) == tsn + 3u);
        srv.wire->tail = srv.wire->head;
        tailrtc_sctp_tick(srv.sctp, now);
        now += 25u;
        tsn += 4u;
        ssn = (uint16_t)(ssn + 2u);
    }
    CHECK(tailrtc_sctp_is_established(srv.sctp));
    CHECK(srv.ctx->msg_count == 300000);
    printf("SCTP soak: 2500 virtual seconds, 100000 mouse drops, 200000 reordered keys, TSN/SSN wrap: PASS\n");
    sctp_ep_destroy(&srv);
}

void test_sctp_bidirectional_loss_recovery(void)
{
    sctp_ep_t a, b;
    sctp_ep_init(&a, 1);
    sctp_ep_init(&b, 0);
    uint64_t now = 10000u;
    tailrtc_sctp_start(a.sctp, now);
    pump_wires(a.sctp, a.wire, b.sctp, b.wire, &now, 10);
    a.wire->drop_every_n = 3;
    b.wire->drop_every_n = 4;
    uint8_t message[1024] = {5u};
    for (unsigned i = 0u; i < 300u; i++) {
        CHECK(tailrtc_sctp_send_message(a.sctp, 0u, 53u, message, sizeof(message), now) == 0);
    }
    /* Drop all packets during a five-second SCTP outage. */
    for (unsigned i = 0u; i < 50u; i++) {
        a.wire->tail = a.wire->head;
        b.wire->tail = b.wire->head;
        now += 100u;
        tailrtc_sctp_tick(a.sctp, now);
        tailrtc_sctp_tick(b.sctp, now);
    }
    a.wire->tail = a.wire->head;
    b.wire->tail = b.wire->head;
    pump_wires(a.sctp, a.wire, b.sctp, b.wire, &now, 10000);
    CHECK(b.ctx->msg_count == 300);
    CHECK(a.wire->dropped_count > 0);
    CHECK(b.wire->dropped_count > 0);
    CHECK(tailrtc_sctp_is_established(a.sctp));
    CHECK(tailrtc_sctp_is_established(b.sctp));
    printf("SCTP outage: 5 seconds, DATA loss 1/3, SACK loss 1/4, 300 reliable messages recovered: PASS\n");
    sctp_ep_destroy(&a);
    sctp_ep_destroy(&b);
}
