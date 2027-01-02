"""Directory Open's disk-management workspace. Use the existing verified creator and
read-only probes. File browsing and eject go through Directory Open's mount manager."""
import os
from pathlib import Path
import threading
import hdf
import toolbox_gtk as ui
from gi.repository import Gtk, GLib, Gio, Gdk
import dopen_host

HERE = Path(__file__).resolve().parent
hdf.BIN = HERE
hdf.CHECK = HERE / 'pfs3check'
view = None

def locate(root, name):
    if root.get_name() == name:
        return root
    child = root.get_first_child()
    while child:
        found = locate(child, name)
        if found:
            return found
        child = child.get_next_sibling()
    return None

def partitions(path):
    if not path.is_file() or path.is_symlink():
        raise ValueError('Choose a regular HDF file.')
    rows = []
    for line in hdf.run(HERE / 'dopen-pfs3fs', '--probe', path).splitlines():
        idx, dev, _, size = line.split('\t')
        opts = ['--raw'] if idx == 'raw' else ['--partition', idx]
        text = hdf.run(hdf.BIN / 'pfs3tool', 'info', path, *opts)
        values = dict(x.split(':', 1) for x in text.splitlines() if ':' in x)
        block = int(values['Filesystem block'].split()[0])
        capacity = int(values['Volume logical blocks'].split()[0]) * block
        free = min(capacity, max(0, int(values['Free blocks']) -
                  int(values['Always-free reserve'])) * block)
        options = values['Options']
        profile = ('Indexed PFS3' + (' + large files' if 'LARGEFILE' in options else '')
                   if 'INDEXING' in options else 'Large-file PFS2' if 'LARGEFILE' in options
                   else values['Root disk type'].strip().split()[0])
        rows.append((idx, dev, values['Volume name'].strip(), capacity, free, profile))
    if not rows:
        raise ValueError('No supported PFS volumes.')
    return rows, path.stat()

class DiskWorkspace(Gtk.Box):
    def __init__(self, owner):
        super().__init__(orientation=Gtk.Orientation.VERTICAL, spacing=10)
        self.owner, self.image, self.rows = owner, None, []
        self.selected, self.busy, self.wizard, self._chooser = 0, False, None, None
        self.settings = ui.Settings()
        self._selection_key = None
        backup = self.settings.data.get('backup')
        self.backup = Path(backup) if isinstance(backup,str) and backup else Path.home()/'AmiDisk Backups'
        self.recent = Gtk.MenuButton(label='Recent images')
        self.recent_pop = Gtk.Popover()
        self.recent_list = ui.box(ui.V, 3, 8)
        self.recent_pop.set_child(self.recent_list)
        self.recent.set_popover(self.recent_pop)
        self.recent_pop.connect('show', lambda *_: self.history())
        for side in ('top','bottom','start','end'):
            getattr(self, 'set_margin_'+side)(16)
        bar = ui.box(ui.H, 8)
        self.new_button = ui.btn('Create Amiga drive…', self.create, 'suggested-action')
        self.open_button = ui.btn('Open HDF…', self.choose)
        self.refresh_button = ui.btn('Refresh', self.refresh)
        self.backups_button = Gtk.MenuButton(label='Backup folder')
        backup_menu = Gtk.Popover()
        backup_actions = ui.box(ui.V, 4, 8)
        backup_actions.append(ui.btn('Open backup folder',lambda:(backup_menu.popdown(),self.open_backups()),'flat'))
        backup_actions.append(ui.btn('Choose backup folder…',lambda:(backup_menu.popdown(),self.choose_backup()),'flat'))
        backup_menu.set_child(backup_actions)
        self.backups_button.set_popover(backup_menu)
        for button in (self.new_button, self.open_button, self.recent, self.refresh_button,self.backups_button):
            bar.append(button)
        self.append(bar)
        self.name = ui.lab('No disk image selected', 'title-2', True)
        self.name.set_selectable(True)
        self.append(self.name)
        self.capacity = ui.lab('Create a new drive or open an existing HDF.', 'dim-label', True)
        self.append(self.capacity)
        self.tiles = ui.box(ui.H, 6)
        tile_scroll = Gtk.ScrolledWindow()
        tile_scroll.set_policy(Gtk.PolicyType.AUTOMATIC, Gtk.PolicyType.NEVER)
        tile_scroll.set_child(self.tiles)
        self.append(tile_scroll)
        self.detail = ui.lab('', wrap=True)
        self.append(self.detail)
        self.partition_buttons = ui.box(ui.H, 8)
        self.dopen_menu = Gtk.MenuButton(label='Open in Directory Open')
        self.dopen_pop = Gtk.Popover()
        dopen_actions = ui.box(ui.V, 4, 8)
        self.dopen_write = ui.btn('Read & write…', lambda:self.open_from_menu(False, True), 'flat')
        self.dopen_read = ui.btn('Read-only', lambda:self.open_from_menu(False, False), 'flat')
        for button in (self.dopen_write, self.dopen_read):
            dopen_actions.append(button)
        self.dopen_pop.set_child(dopen_actions)
        self.dopen_menu.set_popover(self.dopen_pop)
        self.linux_menu = Gtk.MenuButton(label='Open in Linux')
        self.linux_pop = Gtk.Popover()
        linux_actions = ui.box(ui.V, 4, 8)
        self.linux_read = ui.btn('Read-only', lambda:self.open_from_menu(True, False), 'flat')
        self.linux_write = ui.btn('Read & write…', lambda:self.open_from_menu(True, True), 'flat')
        self.linux_show = ui.btn('Show mounted partition', self.show_mounted_linux, 'flat')
        for button in (self.linux_read, self.linux_write, self.linux_show):
            linux_actions.append(button)
        self.linux_pop.set_child(linux_actions)
        self.linux_menu.set_popover(self.linux_pop)
        self.linux_pop.connect('show', lambda *_:self.controls())
        self.check = ui.btn('Check partition', self.verify)
        self.games = ui.btn('Use for games & demos…', self.use_for_games)
        self.eject = ui.btn('Eject image', self.eject_image)
        for w in (self.dopen_menu,self.linux_menu,self.check,self.games,self.eject):
            self.partition_buttons.append(w)
        self.append(self.partition_buttons)
        self.append(Gtk.Separator())
        self.append(ui.lab('Resize or repartition existing images', 'heading'))
        self.append(ui.lab('The current LibPFS3 backend cannot resize existing HDFs or populated PFS partitions. '
                           'Create a new image with the required capacity and copy files in Directory Open. '
                           'The original is left unchanged. Boot and metadata compatibility must be checked separately.', 'dim-label', True))
        self.append(ui.expand(ui.box(), False))
        self.status = ui.lab('', wrap=True)
        self.append(self.status)
        target = Gtk.DropTarget.new(Gdk.FileList.__gtype__, Gdk.DragAction.COPY)
        target.connect('drop', self.drop_image)
        self.add_controller(target)
        self.controls()

    def drop_image(self, target, value, x, y):
        if self.busy or self.wizard: return False
        files = value.get_files()
        if len(files)!=1: return False
        path=files[0].get_path()
        if not path: return False
        self.load(path)
        return True

    def open_backups(self):
        try:
            self.backup.mkdir(mode=0o700,parents=True,exist_ok=True)
            Gio.AppInfo.launch_default_for_uri(Gio.File.new_for_path(str(self.backup)).get_uri(),None)
        except (OSError, GLib.Error) as exc:
            ui.warning(self.owner,'Backup folder',str(exc))

    def choose_backup(self):
        def chosen(paths):
            self.backup=paths[0]
            self.settings.save(backup=str(self.backup))
        ui.choose_paths(self.owner,'Choose backup folder',Gtk.FileChooserAction.SELECT_FOLDER,chosen,initial=self.backup)

    def controls(self):
        available = bool(self.rows) and not self.busy
        mounted = self.image is not None and dopen_host.files_mounted(str(self.image))
        available = available and not mounted
        for button in (self.dopen_menu,self.dopen_read,self.linux_read,self.check):
            button.set_sensitive(available)
        writable = available and self.image.suffix.lower()!='.bak' and os.access(self.image,os.W_OK)
        for button in (self.games,self.dopen_write,self.linux_write):
            button.set_sensitive(writable)
        self.linux_menu.set_sensitive(available or (mounted and not self.busy))
        self.linux_show.set_visible(mounted)
        self.linux_show.set_sensitive(mounted and not self.busy)
        for button in (self.linux_read,self.linux_write):
            button.set_visible(not mounted)
        self.eject.set_sensitive(mounted and not self.busy)
        self.new_button.set_sensitive(not self.busy)
        self.open_button.set_sensitive(not self.busy)
        self.recent.set_sensitive(not self.busy)
        self.backups_button.set_sensitive(not self.busy)
        self.refresh_button.set_sensitive(self.image is not None and not self.busy)
        self.tiles.set_sensitive(not self.busy)

    def history(self):
        ui.clear(self.recent_list)
        paths = self.settings.data.get('recent', [])
        if not isinstance(paths, list): paths = []
        valid = []
        for path in paths[:15]:
            try:
                p = Path(path)
                if p.is_file() and not p.is_symlink():
                    valid.append(str(p))
                    button = ui.btn(p.name+' — '+str(p.parent), lambda p=p:self.open_recent(p),'flat')
                    self.recent_list.append(button)
            except (TypeError, OSError, ValueError): pass
        if not valid: self.recent_list.append(ui.lab('No recent images','dim-label'))

    def open_recent(self, path):
        self.recent_pop.popdown()
        self.load(path)

    def choose(self):
        ui.choose_paths(self.owner, 'Open existing HDF', Gtk.FileChooserAction.OPEN,
                        lambda paths:self.load(paths[0]), images=True)

    def create(self):
        if self.busy or self.wizard: return
        self.wizard = ui.Wizard(self.owner, self.load)
        self.wizard.set_destroy_with_parent(True)
        self.wizard.connect('close-request', self.wizard_close)
        self.wizard.present()

    def wizard_close(self, wizard):
        if wizard.busy: return True
        self.wizard = None
        return False

    def run(self, message, work, done):
        if self.busy: return
        self.busy = True
        self.status.set_text(message)
        self.controls()
        def finish(result, error):
            self.busy = False
            self.controls()
            if error:
                self.status.set_text('Operation stopped — '+error+('\nIf the image is open in Games & demos or an emulator, close it there and Refresh.' if self.image else ''))
            else:
                self.status.set_text('')
                done(result)
            return GLib.SOURCE_REMOVE
        def worker():
            try: result, error = work(), None
            except Exception as exc: result, error = None, str(exc) or repr(exc)
            GLib.idle_add(finish, result, error)
        threading.Thread(target=worker, daemon=True).start()

    def load(self, path):
        if self.busy: return
        p = Path(path).absolute()
        if p != self.image:
            self._selection_key = None
        self.image = p
        self.rows = []
        ui.clear(self.tiles)
        self.name.set_text(p.name)
        self.capacity.set_text(str(p))
        self.detail.set_text('')
        if dopen_host.files_mounted(str(p)):
            self.capacity.set_text('Drive mounted by Directory Open — eject to refresh usage and partition details.')
            self.status.set_text('Eject the image before changing partitions or using it for games and demos.')
            self.controls()
            return
        self.run('Inspecting disk…', lambda:partitions(p), self.loaded)

    def loaded(self, result):
        self.rows, stat = result
        self.capacity.set_text(f'{ui.sizes(stat.st_size)} virtual capacity   •   {ui.sizes(stat.st_blocks*512)} allocated on Linux')
        previous = self.settings.data.get('recent', [])
        if not isinstance(previous, list): previous = []
        self.settings.save(recent=([str(self.image)]+[p for p in previous if p!=str(self.image)])[:15])
        i = next((i for i,row in enumerate(self.rows) if row[:3] == self._selection_key), 0)
        self.select(i)

    def refresh(self):
        if self.image: self.load(self.image)

    def select(self, i):
        self.selected = i
        self._selection_key = self.rows[i][:3]
        ui.clear(self.tiles)
        for k,(idx,dev,name,cap,free,profile) in enumerate(self.rows):
            tile = ui.UsageTile(('' if idx=='raw' else dev+' — ')+name,cap,free,k==i,lambda k=k:self.select(k))
            self.tiles.append(tile)
        idx,dev,name,cap,free,profile = self.rows[i]
        self.detail.set_text(f'{name}:  •  {profile}  •  {ui.sizes(cap-free,cap)} used (including reserved)  •  {ui.sizes(free,cap)} available')
        self.controls()

    def open_from_menu(self, linux, write):
        (self.linux_pop if linux else self.dopen_pop).popdown()
        self.open_volume(write, linux)

    def show_mounted_linux(self):
        self.linux_pop.popdown()
        if self.image and not self.busy and dopen_host.files_mounted(str(self.image)):
            dopen_host.show_mounted_linux(str(self.image))

    def open_volume(self, write, linux=False):
        self.controls()
        control = (self.linux_write if write else self.linux_read) if linux else (
            self.dopen_write if write else self.dopen_read)
        if self.busy or not self.rows or not control.get_sensitive(): return
        idx = self.rows[self.selected][0]
        image = str(self.image)
        def action():
            dopen_host.open_volume(image, -1 if idx=='raw' else int(idx), write, linux)
            self.controls()
        if write:
            ui.confirm(self.owner,'Open in Linux with write access' if linux else 'Open in Directory Open with write access',
                       'Eject the image from emulators and other tools first. '
                       'Keep your own verified backup. Directory Open uses transaction recovery, with no automatic full-image backup. '
                       'Eject in Directory Open when finished. Continue?',action)
        else: action()

    def use_for_games(self):
        if self.games.get_sensitive() and self.rows:
            dopen_host.use_for_games(str(self.image), self.rows[self.selected][0])

    def eject_image(self):
        if self.image: dopen_host.eject_volume(str(self.image))

    def verify(self):
        if self.rows:
            image, idx = self.image, self.rows[self.selected][0]
            self.run('Checking partition…', lambda:hdf.verify(image,idx),
                     lambda _:self.status.set_text('Filesystem structural checks passed (not a file-content comparison).'))

def show(path=None):
    global view
    if view is None:
        windows = Gtk.Window.get_toplevels()
        owner = next(windows.get_item(i) for i in range(windows.get_n_items())
                     if windows.get_item(i).get_name() == 'dopen-main-window')
        holder = locate(owner, 'dopen-disk-holder')
        view = DiskWorkspace(owner)
        holder.append(view)
        view.set_vexpand(True)
    if path: view.load(path)
    elif view.image and not view.busy:
        # Let any explicit image-open request triggered by the tab switch go first.
        GLib.idle_add(lambda: (view.refresh(), GLib.SOURCE_REMOVE)[1])

def can_close():
    if view is None: return True
    if view.busy or view.wizard or getattr(view.owner,'_chooser',None):
        ui.warning(view.owner,'Disk operation in progress','Finish or cancel the disk operation before closing Directory Open.')
        return False
    return True
