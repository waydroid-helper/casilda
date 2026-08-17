executable('compositor',
  sources: 'compositor.c',
  dependencies: [casilda_dep],
)

executable('nested',
  sources: 'nested.c',
  dependencies: [casilda_dep],
)

wl_dep = dependency('wayland-client')
wl_mod = import('wayland')

xml = wl_mod.find_protocol('xdg-shell')
xdg_shell = wl_mod.scan_xml(xml)

executable('client',
  sources: ['client.c', xdg_shell],
  dependencies: [wl_dep],
  override_options: [
    'warning_level=1'
  ]
)
