project(
  'dopen',
  'c',
  version: '2.0.0',
  default_options: [
    'c_std=c11',
    'warning_level=3',
    'buildtype=debugoptimized',
  ],
)

gtk = dependency('gtk4', version: '>=4.10')
gdk_pixbuf = dependency('gdk-pixbuf-2.0')
fuse3 = dependency('fuse3', version: '>=3.14')
threads = dependency('threads')
python_embed = dependency('python3-embed')
gmodule = dependency('gmodule-2.0')
pfs3_include = include_directories('vendor/libpfs3')

sources = files(
  'src/main.c',
  'src/lister.c',
  'src/drives.c',
  'src/cloud.c',
  'src/operations.c',
  'src/amiga_bridge.c',
  'src/pfs3_mount.c',
  'src/workspace.c',
)

executable(
  'dopen-pfs3fs',
  files(
    'src/pfs3fs.c',
    'vendor/libpfs3/pfs3.c',
    'vendor/libpfs3/pfs3_write.c',
    'vendor/libpfs3/pfs3_transaction.c',
  ),
  include_directories: pfs3_include,
  dependencies: [fuse3, threads],
  install: true,
)

executable(
  'dopen',
  sources,
  dependencies: [gtk, gdk_pixbuf, python_embed, gmodule],
  install: true,
)

install_data(
  'tools/dopen-icon-helper',
  'tools/dopen-lha-helper',
  install_dir: get_option('bindir'),
  install_mode: 'rwxr-xr-x',
)


install_data(
  'data/org.dopen.dopen.desktop',
  install_dir: join_paths(get_option('datadir'), 'applications'),
)

install_data(
  'data/dopen.png',
  install_dir: join_paths(get_option('datadir'), 'icons', 'hicolor', '64x64', 'apps'),
)

install_data(
  'README.md',
  'CHANGELOG.md',
  'CUSTOM-BUTTON-MACROS.txt',
  'COPYING',
  'PFS3-MOUNTING.md',
  'AUDIT-1.0.2.md',
  'DOPEN-2.0.md',
  'vendor/libpfs3/NOTICE',
  'vendor/libpfs3/LICENSE',
  install_dir: join_paths(get_option('datadir'), 'doc', 'dopen'),
)

# Private CLI tools for disk creation and checking; no global names replaced.
disk_dir = '/usr/lib/dopen/disk'
backend = static_library('dopen-pfs3-core',
  files('vendor/libpfs3/pfs3.c', 'vendor/libpfs3/pfs3_write.c', 'vendor/libpfs3/pfs3_transaction.c'),
  include_directories: pfs3_include,
)
foreach tool : ['main', 'rwtool']
  name = tool == 'main' ? 'pfs3tool' : 'pfs3rw'
  executable(name, 'vendor/libpfs3/' + tool + '.c',
    link_with: backend, include_directories: pfs3_include,
    install: true, install_dir: disk_dir)
endforeach
executable('pfs3check', 'vendor/libpfs3/checker/pfs3check.c',
  install: true, install_dir: disk_dir)
install_data('disk/hdf.py', 'disk/toolbox_gtk.py', 'disk/disk_workspace.py',
  install_dir: disk_dir)
install_subdir('disk/handlers', install_dir: disk_dir)
install_data('vendor/libpfs3/UPSTREAM-COMMIT', 'vendor/libpfs3/DOPEN-DATESTAMP.patch', 'vendor/libpfs3/checker/LICENSE',
  install_dir: '/usr/share/doc/dopen/backend')
