project(
  'fap-transport',
  'c',
  version: '0.1.0',
  default_options: ['buildtype=release', 'c_std=gnu11', 'warning_level=3'],
)

dpdk = dependency('libdpdk', method: 'pkg-config', static: true)
numa = dependency('numa')
systemd = declare_dependency(link_args: ['/lib/x86_64-linux-gnu/libsystemd.so.0'])
cc = meson.get_compiler('c')
math = cc.find_library('m', required: true)

executable(
  'fap-transport',
  ['main.c', 'baselines.c', 'fpcc.c', 'ooo_send.c', 'path_selector.c', 'window.c'],
  dependencies: [dpdk, numa, systemd, math],
  install: false,
)
