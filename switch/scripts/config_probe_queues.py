LIBDRIVER = "/root/SDE/9.0.0/bf-sde-9.0.0/install/lib/libdriver.so"
NORMAL_QID = 0
BW_PROBE_QID = 1
NORMAL_PRIORITY = 7
BW_PROBE_PRIORITY = 0
TOFINO_CELL_BYTES = 80
FAP_MTU_BYTES = 4096
ETHERNET_HEADER_BYTES = 14
PATH_HEADER_BYTES = 12
BW_PROBE_QUEUE_PACKETS = 4


def configure_probe_queues(ports,
                           libdriver="/root/SDE/9.0.0/bf-sde-9.0.0/install/lib/libdriver.so"):
    import ctypes

    normal_qid = 0
    bw_probe_qid = 1
    normal_priority = 7
    bw_probe_priority = 0
    tofino_cell_bytes = 80
    fap_mtu_bytes = 4096
    ethernet_header_bytes = 14
    path_header_bytes = 12
    bw_probe_queue_packets = 4

    driver = ctypes.CDLL(libdriver)
    priority_set = driver.bf_tm_sched_q_priority_set
    remaining_priority_set = driver.bf_tm_sched_q_remaining_bw_priority_set
    gmin_set = driver.bf_tm_q_guaranteed_min_limit_set
    app_pool_set = driver.bf_tm_q_app_pool_usage_set
    tail_drop_enable = driver.bf_tm_q_tail_drop_enable
    color_drop_disable = driver.bf_tm_q_color_drop_disable
    for function in (priority_set, remaining_priority_set):
        function.argtypes = [ctypes.c_int, ctypes.c_int,
                             ctypes.c_int, ctypes.c_int]
        function.restype = ctypes.c_int
    app_pool_set.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_int,
                             ctypes.c_int, ctypes.c_uint32, ctypes.c_int,
                             ctypes.c_uint32]
    app_pool_set.restype = ctypes.c_int
    for function in (gmin_set,):
        function.argtypes = [ctypes.c_int, ctypes.c_int,
                             ctypes.c_int, ctypes.c_uint32]
        function.restype = ctypes.c_int
    drop_clear = driver.bf_tm_q_drop_count_clear
    watermark_clear = driver.bf_tm_q_watermark_clear
    for function in (tail_drop_enable, color_drop_disable, drop_clear,
                     watermark_clear):
        function.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_int]
        function.restype = ctypes.c_int

    probe_frame_bytes = (fap_mtu_bytes + ethernet_header_bytes +
                         path_header_bytes)
    probe_limit_cells = ((bw_probe_queue_packets * probe_frame_bytes +
                          tofino_cell_bytes - 1) // tofino_cell_bytes)

    def checked(function, name, *args):
        status = function(*args)
        if status != 0:
            raise RuntimeError("{}{} failed: {}".format(name, args, status))

    for port in sorted(set(ports)):
        checked(priority_set, "bf_tm_sched_q_priority_set",
                0, port, normal_qid, normal_priority)
        checked(priority_set, "bf_tm_sched_q_priority_set",
                0, port, bw_probe_qid, bw_probe_priority)
        checked(remaining_priority_set,
                "bf_tm_sched_q_remaining_bw_priority_set",
                0, port, normal_qid, normal_priority)
        checked(remaining_priority_set,
                "bf_tm_sched_q_remaining_bw_priority_set",
                0, port, bw_probe_qid, bw_probe_priority)
        checked(gmin_set, "bf_tm_q_guaranteed_min_limit_set",
                0, port, bw_probe_qid, 0)
        checked(app_pool_set, "bf_tm_q_app_pool_usage_set",
                0, port, bw_probe_qid, 4, probe_limit_cells, 9, 0)
        checked(color_drop_disable, "bf_tm_q_color_drop_disable",
                0, port, bw_probe_qid)
        checked(tail_drop_enable, "bf_tm_q_tail_drop_enable",
                0, port, bw_probe_qid)
        checked(drop_clear, "bf_tm_q_drop_count_clear",
                0, port, bw_probe_qid)
        checked(watermark_clear, "bf_tm_q_watermark_clear",
                0, port, bw_probe_qid)
        print("probe_queue port={} normal_q={} prio={} probe_q={} prio={} "
              "limit={}cells (~{} probe packets)".format(
                  port, normal_qid, normal_priority, bw_probe_qid,
                  bw_probe_priority, probe_limit_cells,
                  bw_probe_queue_packets))
