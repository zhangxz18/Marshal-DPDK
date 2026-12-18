#include <core.p4>
#include <tna.p4>

const bit<16> ETHERTYPE_IPV4 = 0x0800;
const bit<16> ETHERTYPE_FAP_PATH = 0x88b5;
const bit<8> IPPROTO_UDP = 17;
const bit<2> ECN_CE = 3;
const bit<19> ECN_THRESHOLD_CELLS = 512;
const bit<32> FAP_WIRE_MAGIC = 0x46415031;
const bit<8> FAP_PACKET_BW_PROBE = 3;
const bit<5> NORMAL_QID = 0;
const bit<5> BW_PROBE_QID = 1;

typedef bit<9> port_id_t;

header ethernet_h {
    bit<48> dst_addr;
    bit<48> src_addr;
    bit<16> ether_type;
}

header path_h {
    bit<4> version;
    bit<4> path_id;
    bit<16> stage;
    bit<16> reserved;
    bit<32> timestamp;
    bit<16> inner_type;
}

header ipv4_h {
    bit<4> version;
    bit<4> ihl;
    bit<8> diffserv;
    bit<16> total_len;
    bit<16> identification;
    bit<3> flags;
    bit<13> frag_offset;
    bit<8> ttl;
    bit<8> protocol;
    bit<16> hdr_checksum;
    bit<32> src_addr;
    bit<32> dst_addr;
}

header udp_h {
    bit<16> src_port;
    bit<16> dst_port;
    bit<16> length;
    bit<16> checksum;
}

header fap_h {
    bit<32> magic;
    bit<8> version;
    bit<8> packet_type;
    bit<8> path_id;
    bit<8> flags;
    bit<32> flow_id;
    bit<32> payload_len;
    bit<64> seq;
    bit<64> tx_timestamp;
}

struct header_t {
    ethernet_h ethernet;
    path_h path;
    ipv4_h ipv4;
    udp_h udp;
    fap_h fap;
}

struct metadata_t {
    bool from_source;
    bool do_drop;
    port_id_t fixed_port;
    bit<4> selected_path;
    bool ecn_enabled;
    bool ecn_congested;
}

parser SwitchIngressParser(
    packet_in pkt,
    out header_t hdr,
    out metadata_t meta,
    out ingress_intrinsic_metadata_t ig_intr_md)
{
    state start {
        pkt.extract(ig_intr_md);
        pkt.advance(PORT_METADATA_SIZE);
        pkt.extract(hdr.ethernet);
        transition select(hdr.ethernet.ether_type) {
            ETHERTYPE_IPV4: parse_ipv4;
            ETHERTYPE_FAP_PATH: parse_path;
            default: accept;
        }
    }

    state parse_path {
        pkt.extract(hdr.path);
        transition select(hdr.path.inner_type) {
            ETHERTYPE_IPV4: parse_ipv4;
            default: accept;
        }
    }

    state parse_ipv4 {
        pkt.extract(hdr.ipv4);
        transition select(hdr.ipv4.protocol) {
            IPPROTO_UDP: parse_udp;
            default: accept;
        }
    }

    state parse_udp {
        pkt.extract(hdr.udp);
        transition parse_fap;
    }

    state parse_fap {
        pkt.extract(hdr.fap);
        transition accept;
    }
}

control SwitchIngress(
    inout header_t hdr,
    inout metadata_t meta,
    in ingress_intrinsic_metadata_t ig_intr_md,
    in ingress_intrinsic_metadata_from_parser_t ig_prsr_md,
    inout ingress_intrinsic_metadata_for_deparser_t ig_dprsr_md,
    inout ingress_intrinsic_metadata_for_tm_t ig_tm_md)
{
    Counter<bit<64>, bit<32>>(4, CounterType_t.PACKETS_AND_BYTES) path_tx_counter;
    Counter<bit<64>, bit<32>>(4, CounterType_t.PACKETS_AND_BYTES) path_rx_counter;
    Counter<bit<64>, bit<32>>(512, CounterType_t.PACKETS_AND_BYTES) loop_ingress_counter;
    Counter<bit<64>, bit<32>>(1, CounterType_t.PACKETS_AND_BYTES) drop_counter;

    action set_source() {
        meta.from_source = true;
    }

    action set_fixed(port_id_t port) {
        meta.fixed_port = port;
    }

    action port_miss() {
        meta.do_drop = true;
    }

    table port_route {
        key = {
            ig_intr_md.ingress_port: exact;
        }
        actions = {
            set_source;
            set_fixed;
            port_miss;
        }
        const default_action = port_miss();
        size = 16;
    }

    action route_to_loop(port_id_t loop_port) {
        hdr.path.setValid();
        hdr.path.version = 1;
        hdr.path.path_id = meta.selected_path;
        hdr.path.stage = 1;
        hdr.path.reserved = 0;
        hdr.path.timestamp = ig_intr_md.ingress_mac_tstamp[31:0];
        hdr.path.inner_type = ETHERTYPE_IPV4;
        hdr.ethernet.ether_type = ETHERTYPE_FAP_PATH;
        ig_tm_md.ucast_egress_port = loop_port;
        path_tx_counter.count((bit<32>) meta.selected_path);
    }

    action path_miss() {
        meta.do_drop = true;
    }

    table path_route {
        key = {
            meta.selected_path: exact;
        }
        actions = {
            route_to_loop;
            path_miss;
        }
        const default_action = path_miss();
        size = 4;
    }

    action loop_to_final(port_id_t final_port) {
        path_rx_counter.count((bit<32>) hdr.path.path_id);
        hdr.path.setInvalid();
        hdr.ethernet.ether_type = ETHERTYPE_IPV4;
        ig_tm_md.ucast_egress_port = final_port;
    }

    action loop_to_next(port_id_t next_loop_port, bit<16> next_stage) {
        hdr.path.stage = next_stage;
        ig_tm_md.ucast_egress_port = next_loop_port;
    }

    action loop_miss() {
        meta.do_drop = true;
    }

    table loop_route {
        key = {
            ig_intr_md.ingress_port: exact;
            hdr.path.path_id: exact;
        }
        actions = {
            loop_to_next;
            loop_to_final;
            loop_miss;
        }
        const default_action = loop_miss();
        size = 64;
    }

    apply {
        meta.from_source = false;
        meta.do_drop = false;
        meta.fixed_port = 0;
        meta.selected_path = 0;
        ig_dprsr_md.drop_ctl = 0;
        ig_tm_md.qid = NORMAL_QID;

        if (hdr.fap.isValid() && hdr.fap.magic == FAP_WIRE_MAGIC &&
            hdr.fap.packet_type == FAP_PACKET_BW_PROBE) {
            ig_tm_md.qid = BW_PROBE_QID;
        }

        if (hdr.path.isValid()) {
            loop_ingress_counter.count((bit<32>) ig_intr_md.ingress_port);
            loop_route.apply();
        } else {
            port_route.apply();
            if (!meta.do_drop) {
                if (meta.from_source && hdr.ipv4.isValid() && hdr.udp.isValid()) {
                    meta.selected_path = (bit<4>) hdr.udp.src_port[1:0];
                    path_route.apply();
                } else if (meta.fixed_port != 0) {
                    ig_tm_md.ucast_egress_port = meta.fixed_port;
                } else {
                    meta.do_drop = true;
                }
            }
        }

        if (meta.do_drop) {
            drop_counter.count(0);
            ig_dprsr_md.drop_ctl = 1;
        }
    }
}

parser SwitchEgressParser(
    packet_in pkt,
    out header_t hdr,
    out metadata_t meta,
    out egress_intrinsic_metadata_t eg_intr_md)
{
    state start {
        pkt.extract(eg_intr_md);
        pkt.extract(hdr.ethernet);
        transition select(hdr.ethernet.ether_type) {
            ETHERTYPE_IPV4: parse_ipv4;
            ETHERTYPE_FAP_PATH: parse_path;
            default: accept;
        }
    }

    state parse_path {
        pkt.extract(hdr.path);
        transition select(hdr.path.inner_type) {
            ETHERTYPE_IPV4: parse_ipv4;
            default: accept;
        }
    }

    state parse_ipv4 {
        pkt.extract(hdr.ipv4);
        transition select(hdr.ipv4.protocol) {
            IPPROTO_UDP: parse_udp;
            default: accept;
        }
    }

    state parse_udp {
        pkt.extract(hdr.udp);
        transition parse_fap;
    }

    state parse_fap {
        pkt.extract(hdr.fap);
        transition accept;
    }
}

control SwitchEgress(
    inout header_t hdr,
    inout metadata_t meta,
    in egress_intrinsic_metadata_t eg_intr_md,
    in egress_intrinsic_metadata_from_parser_t eg_prsr_md,
    inout egress_intrinsic_metadata_for_deparser_t eg_dprsr_md,
    inout egress_intrinsic_metadata_for_output_port_t eg_oport_md)
{
    Counter<bit<64>, bit<32>>(512, CounterType_t.PACKETS_AND_BYTES) ecn_mark_counter;

    action enable_ecn() {
        meta.ecn_enabled = true;
    }

    table ecn_config {
        key = {
            eg_intr_md.egress_port: exact;
        }
        actions = {
            enable_ecn;
            NoAction;
        }
        const default_action = NoAction();
        size = 16;
    }

    apply {
        meta.ecn_enabled = false;
        meta.ecn_congested = false;
        ecn_config.apply();
        if (meta.ecn_enabled) {
            if (eg_intr_md.deq_qdepth[18:10] != 0) {
                meta.ecn_congested = true;
            } else if (eg_intr_md.deq_qdepth[9:9] == 1) {
                if (eg_intr_md.deq_qdepth[8:0] != 0) {
                    meta.ecn_congested = true;
                }
            }
        }
        if (meta.ecn_congested) {
            if (hdr.ipv4.isValid()) {
                if (hdr.ipv4.diffserv[1:0] != 0) {
                    hdr.ipv4.diffserv[1:0] = ECN_CE;
                    ecn_mark_counter.count((bit<32>) eg_intr_md.egress_port);
                }
            }
        }
    }
}

control SwitchIngressDeparser(
    packet_out pkt,
    inout header_t hdr,
    in metadata_t meta,
    in ingress_intrinsic_metadata_for_deparser_t ig_dprsr_md)
{
    apply {
        pkt.emit(hdr.ethernet);
        pkt.emit(hdr.path);
        pkt.emit(hdr.ipv4);
        pkt.emit(hdr.udp);
        pkt.emit(hdr.fap);
    }
}

control SwitchEgressDeparser(
    packet_out pkt,
    inout header_t hdr,
    in metadata_t meta,
    in egress_intrinsic_metadata_for_deparser_t eg_dprsr_md)
{
    Checksum() ipv4_checksum;

    apply {
        if (hdr.ipv4.isValid()) {
            hdr.ipv4.hdr_checksum = ipv4_checksum.update(
                {hdr.ipv4.version,
                 hdr.ipv4.ihl,
                 hdr.ipv4.diffserv,
                 hdr.ipv4.total_len,
                 hdr.ipv4.identification,
                 hdr.ipv4.flags,
                 hdr.ipv4.frag_offset,
                 hdr.ipv4.ttl,
                 hdr.ipv4.protocol,
                 hdr.ipv4.src_addr,
                 hdr.ipv4.dst_addr});
        }
        pkt.emit(hdr.ethernet);
        pkt.emit(hdr.path);
        pkt.emit(hdr.ipv4);
        pkt.emit(hdr.udp);
        pkt.emit(hdr.fap);
    }
}

Pipeline(
    SwitchIngressParser(),
    SwitchIngress(),
    SwitchIngressDeparser(),
    SwitchEgressParser(),
    SwitchEgress(),
    SwitchEgressDeparser()
) pipe;

Switch(pipe) main;
