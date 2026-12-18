# 70G logical capacity, 14-stage delayed fourth path.
PATH_RATES_KBPS = [25000000, 20000000, 15000000, 10000000]
HETEROGENEOUS_DELAY = True
DELAY_PATH_STAGES = 14
exec(open('/root/fap_nsdi27_20260916/config_dualswitch.py').read())
