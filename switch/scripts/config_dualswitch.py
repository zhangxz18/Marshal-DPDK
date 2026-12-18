# Tofino1: host dev132 -> logical paths -> trunk dev56.
# No loop uses dev56 or the physically attached F1 dev164.
PROGRAM = "rps_4path_tna"
HOST1_PORT = 132
HOST2_PORT = 56
LOOP_PORTS = [140, 148, 156, 172]
DELAY_PATH_PORTS = [
    172, 180, 188, 48, 40, 32, 24,
    16, 8, 0, 4, 12, 20, 28, 36, 44, 52, 60,
    184, 176, 168, 160, 144, 152, 128, 136,
]
try:
    PATH_RATES_KBPS
except NameError:
    PATH_RATES_KBPS = [25000000, 25000000, 12500000, 12500000]
try:
    HETEROGENEOUS_DELAY
except NameError:
    HETEROGENEOUS_DELAY = False
try:
    DELAY_PATH_STAGES
except NameError:
    DELAY_PATH_STAGES = len(DELAY_PATH_PORTS)
if not 1 <= DELAY_PATH_STAGES <= len(DELAY_PATH_PORTS):
    raise ValueError('Invalid path3 stage count')
if HETEROGENEOUS_DELAY:
    DELAY_PATH_PORTS = DELAY_PATH_PORTS[:DELAY_PATH_STAGES]
else:
    DELAY_PATH_PORTS = [172]
FAP_MTU_BYTES = 4096
ETHERNET_HEADER_BYTES = 14
PATH_HEADER_BYTES = 12
SHAPER_BURST_BYTES = (FAP_MTU_BYTES + ETHERNET_HEADER_BYTES +
                      PATH_HEADER_BYTES)
ECN_THRESHOLD_CELLS = 512
LIBDRIVER = "/root/SDE/9.0.0/bf-sde-9.0.0/install/lib/libdriver.so"

exec(open("/root/fap_nsdi27_20260916/config_probe_queues.py").read())


def configure_port_shaper(port, rate_kbps, libdriver=LIBDRIVER,
                          burst_bytes=SHAPER_BURST_BYTES):
    import ctypes

    driver = ctypes.CDLL(libdriver)
    set_rate = driver.bf_tm_sched_port_shaping_rate_set
    set_rate.argtypes = [
        ctypes.c_int,
        ctypes.c_int,
        ctypes.c_bool,
        ctypes.c_uint32,
        ctypes.c_uint32,
    ]
    set_rate.restype = ctypes.c_int
    enable = driver.bf_tm_sched_port_shaping_enable
    enable.argtypes = [ctypes.c_int, ctypes.c_int]
    enable.restype = ctypes.c_int

    status = set_rate(0, port, False, burst_bytes, rate_kbps)
    if status != 0:
        raise RuntimeError("set shaper port {} failed: {}".format(port, status))
    status = enable(0, port)
    if status != 0:
        raise RuntimeError("enable shaper port {} failed: {}".format(port, status))
    print("shaper port={} rate={}kbps burst={}B".format(
        port, rate_kbps, burst_bytes))


p = getattr(bfrt, PROGRAM)
ig = p.pipe.SwitchIngress
eg = p.pipe.SwitchEgress

for table in (ig.port_route, ig.path_route, ig.loop_route, eg.ecn_config):
    try:
        table.clear()
    except Exception:
        for entry in list(table.get(regex=True, return_ents=True)):
            entry.remove()

ig.port_route.add_with_set_source(ingress_port=HOST1_PORT)
ig.port_route.add_with_set_fixed(ingress_port=HOST2_PORT, port=HOST1_PORT)

for path_id, loop_port in enumerate(LOOP_PORTS):
    ig.path_route.add_with_route_to_loop(
        selected_path=path_id,
        loop_port=loop_port,
    )

for path_id, loop_port in enumerate(LOOP_PORTS[:3]):
    ig.loop_route.add_with_loop_to_final(
        ingress_port=loop_port,
        path_id=path_id,
        final_port=HOST2_PORT,
    )

for stage, ingress_port in enumerate(DELAY_PATH_PORTS[:-1], start=1):
    ig.loop_route.add_with_loop_to_next(
        ingress_port=ingress_port,
        path_id=3,
        next_loop_port=DELAY_PATH_PORTS[stage],
        next_stage=stage + 1,
    )
ig.loop_route.add_with_loop_to_final(
    ingress_port=DELAY_PATH_PORTS[-1],
    path_id=3,
    final_port=HOST2_PORT,
)

for path_id, loop_port in enumerate(LOOP_PORTS):
    configure_port_shaper(loop_port, PATH_RATES_KBPS[path_id])
    for counter in (ig.path_tx_counter, ig.path_rx_counter):
        counter.mod(path_id, counter_spec_pkts=0, counter_spec_bytes=0)

for loop_port in sorted(set(LOOP_PORTS + DELAY_PATH_PORTS)):
    ig.loop_ingress_counter.mod(
        loop_port, counter_spec_pkts=0, counter_spec_bytes=0)

for loop_port in LOOP_PORTS:
    eg.ecn_config.add_with_enable_ecn(
        egress_port=loop_port,
    )
    eg.ecn_mark_counter.mod(
        loop_port, counter_spec_pkts=0, counter_spec_bytes=0)

ig.drop_counter.mod(0, counter_spec_pkts=0, counter_spec_bytes=0)
configure_probe_queues(
    [HOST1_PORT, HOST2_PORT] + LOOP_PORTS + DELAY_PATH_PORTS)

print("configured dual-switch rates_kbps={} path3_stages={} ECN=40KiB".format(PATH_RATES_KBPS, len(DELAY_PATH_PORTS)))
ig.port_route.dump()
ig.path_route.dump()
ig.loop_route.dump()
