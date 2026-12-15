project('phosh-stone-refresh-rate-quick-setting', 'c',
  version: '1',
  license: 'GPL-3.0-or-later',
  default_options: ['warning_level=2', 'c_std=gnu11'])

name = 'stone-refresh-rate-quick-setting'
plugins = dependency('phosh-plugins', version: '>= 0.49')
plugins_dir = plugins.get_variable(pkgconfig: 'quick_setting_plugins_dir')

shared_module('phosh-plugin-' + name,
  'src/stone-refresh-rate-quick-setting.c',
  c_args: [
    '-DG_LOG_DOMAIN="phosh-plugin-@0@"'.format(name),
    '-DPLUGIN_NAME="@0@"'.format(name),
    '-Wno-unused-parameter',
  ],
  dependencies: [plugins, dependency('gtk+-3.0'), dependency('gio-2.0')],
  include_directories: include_directories('phosh'),
  install: true,
  install_dir: plugins_dir)

conf = configuration_data()
conf.set('name', name)
conf.set('plugins_dir', plugins_dir)
configure_file(input: name + '.plugin.in', output: name + '.plugin',
  configuration: conf, install: true, install_dir: plugins_dir)
