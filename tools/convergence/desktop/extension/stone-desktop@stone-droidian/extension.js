// stone external desktop (docs/desktop-convergence.md, route C), on the nested
// GNOME Shell only (stone-desktop turns it on in the desktop's own database):
//
// - The clipboard, for stone-input, which carries it to and from the PC's
//   viewer: org.stone.Desktop at /org/stone/Desktop on the desktop's own D-Bus
//   session. ClipboardChanged(mime, data) when an app here copies text or a
//   PNG image; SetClipboard(mime, data) puts the PC's in. Its own copies
//   aren't sent back.
// - The keyboard's volume and media keys: on GNOME, gnome-settings-daemon
//   handles them, and it doesn't run for this desktop. Volume keys change the
//   desktop's own sink (PULSE_SINK, the sound going to the PC), with GNOME's
//   on-screen level; media keys go to its media players (MPRIS); the mic mute
//   key mutes its microphone (PULSE_SOURCE, the PC's microphone).
// - Android apps (Andromeda) hidden from the app grid, search and the dock:
//   their launcher (andromeda app launch) finds Android through the phone's
//   own D-Bus session, and Android draws on the phone's screen; from this
//   desktop, which has a D-Bus session of its own, it waited 5 minutes for
//   Android and gave up ("Android did not start"). The phone keeps them.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import * as ParentalControlsManager from 'resource:///org/gnome/shell/misc/parentalControlsManager.js';
import * as Volume from 'resource:///org/gnome/shell/ui/status/volume.js';
import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';

const IFACE = `<node>
  <interface name="org.stone.Desktop">
    <method name="SetClipboard">
      <arg type="s" direction="in" name="mime"/>
      <arg type="ay" direction="in" name="data"/>
    </method>
    <signal name="ClipboardChanged">
      <arg type="s" name="mime"/>
      <arg type="ay" name="data"/>
    </signal>
  </interface>
</node>`;

const TEXT_TYPES = ['text/plain;charset=utf-8', 'UTF8_STRING', 'text/plain'];
const MAX_BYTES = 16 * 1024 * 1024;
const CLIPBOARD = Meta.SelectionType.SELECTION_CLIPBOARD;

const MEDIA_KEYS = {
    'XF86AudioRaiseVolume': 'volume-up',
    'XF86AudioLowerVolume': 'volume-down',
    'XF86AudioMute': 'mute',
    'XF86AudioMicMute': 'mic-mute',
    'XF86AudioPlay': 'PlayPause',
    'XF86AudioPause': 'Pause',
    'XF86AudioStop': 'Stop',
    'XF86AudioNext': 'Next',
    'XF86AudioPrev': 'Previous',
};
const VOLUME_STEP = 0.05;

// An Android app or one of Andromeda's own entries (its full UI, its store,
// its APK installer): the id android.*, or a command that is andromeda's
function isAndroid(appInfo) {
    const id = appInfo.get_id?.() ?? '';
    if (id.startsWith('android.'))
        return true;
    const cmd = appInfo.get_commandline?.() ?? '';
    return /^(\S*\/)?andromeda(\s|$)/.test(cmd);
}

export default class StoneDesktopExtension extends Extension {
    enable() {
        this._selection = global.display.get_selection();
        this._ours = null;
        this._selection.connectObject('owner-changed',
            (_s, type, source) => this._ownerChanged(type, source), this);

        this._dbus = Gio.DBusExportedObject.wrapJSObject(IFACE, this);
        this._dbus.export(Gio.DBus.session, '/org/stone/Desktop');
        this._nameId = Gio.bus_own_name_on_connection(Gio.DBus.session, 'org.stone.Desktop',
            Gio.BusNameOwnerFlags.REPLACE, null, null);

        this._actions = new Map();
        for (const [accel, what] of Object.entries(MEDIA_KEYS)) {
            const action = global.display.grab_accelerator(accel, Meta.KeyBindingFlags.NONE);
            if (action === Meta.KeyBindingAction.NONE)
                continue;
            Main.wm.allowKeybinding(Meta.external_binding_name_for_action(action), Shell.ActionMode.ALL);
            this._actions.set(action, what);
        }
        global.display.connectObject('accelerator-activated',
            (_d, action) => this._key(action), this);

        // The shell asks this before it shows an app (the app grid, search,
        // the dock's favourites, app menus); app-filter-changed redraws them
        this._appFilter = ParentalControlsManager.getDefault();
        const shouldShowApp = this._appFilter.shouldShowApp;
        this._appFilter.shouldShowApp = function (appInfo) {
            if (appInfo && isAndroid(appInfo))
                return false;
            return shouldShowApp.call(this, appInfo);
        };
        this._appFilter.emit('app-filter-changed');
    }

    disable() {
        delete this._appFilter.shouldShowApp;   // the class's own again
        this._appFilter.emit('app-filter-changed');
        this._appFilter = null;
        global.display.disconnectObject(this);
        for (const action of this._actions.keys())
            global.display.ungrab_accelerator(action);
        this._actions = null;
        this._selection.disconnectObject(this);
        this._selection = null;
        this._ours = null;
        Gio.bus_unown_name(this._nameId);
        this._dbus.unexport();
        this._dbus = null;
    }

    // ---- the clipboard ----

    SetClipboard(mime, data) {
        if (mime !== 'image/png')
            mime = 'text/plain;charset=utf-8';
        try {
            this._ours = Meta.SelectionSourceMemory.new(mime, new GLib.Bytes(data));
            this._selection.set_owner(CLIPBOARD, this._ours);
        } catch (e) {
            console.warn(`stone-desktop: clipboard from the PC: ${e.message}`);
        }
    }

    _ownerChanged(type, source) {
        if (type !== CLIPBOARD || !source || source === this._ours)
            return;
        const types = this._selection.get_mimetypes(CLIPBOARD);
        const text = TEXT_TYPES.find(t => types.includes(t));
        const mime = text ?? (types.includes('image/png') ? 'image/png' : null);
        if (!mime)
            return;
        const stream = Gio.MemoryOutputStream.new_resizable();
        this._selection.transfer_async(CLIPBOARD, mime, -1, stream, null, (sel, res) => {
            try {
                sel.transfer_finish(res);
                stream.close(null);
            } catch (e) {
                console.warn(`stone-desktop: reading the clipboard: ${e.message}`);
                return;
            }
            const bytes = stream.steal_as_bytes();
            if (!this._dbus || bytes.get_size() === 0 || bytes.get_size() > MAX_BYTES)
                return;
            this._dbus.emit_signal('ClipboardChanged', GLib.Variant.new_tuple([
                GLib.Variant.new_string(text ? 'text/plain;charset=utf-8' : 'image/png'),
                GLib.Variant.new_from_bytes(new GLib.VariantType('ay'), bytes, true),
            ]));
        });
    }

    // ---- volume and media keys ----

    _key(action) {
        const what = this._actions?.get(action);
        if (!what)
            return;
        if (what === 'volume-up' || what === 'volume-down' || what === 'mute')
            this._volume(what);
        else if (what === 'mic-mute')
            this._micMute();
        else
            this._media(what);
    }

    _sink() {
        const control = Volume.getMixerControl();
        const name = GLib.getenv('PULSE_SINK');
        return (name && control.get_sinks().find(s => s.get_name() === name)) ||
            control.get_default_sink();
    }

    _volume(what) {
        const control = Volume.getMixerControl();
        const sink = this._sink();
        if (!sink)
            return;
        const max = control.get_vol_max_norm();
        if (what === 'mute') {
            sink.change_is_muted(!sink.is_muted);
        } else {
            const step = max * VOLUME_STEP * (what === 'volume-up' ? 1 : -1);
            sink.volume = Math.max(0, Math.min(max, sink.volume + step));
            sink.push_volume();
            if (sink.is_muted && what === 'volume-up')
                sink.change_is_muted(false);
        }
        const muted = what === 'mute' ? !sink.is_muted : sink.is_muted;
        const level = muted ? 0 : sink.volume / max;
        const icon = muted || level === 0 ? 'audio-volume-muted-symbolic'
            : level < 1 / 3 ? 'audio-volume-low-symbolic'
            : level < 2 / 3 ? 'audio-volume-medium-symbolic' : 'audio-volume-high-symbolic';
        Main.osdWindowManager.show(-1, Gio.ThemedIcon.new(icon), null, level, 1);
    }

    _micMute() {
        const control = Volume.getMixerControl();
        const name = GLib.getenv('PULSE_SOURCE');
        const source = (name && control.get_sources().find(s => s.get_name() === name)) ||
            control.get_default_source();
        if (!source)
            return;
        const muted = !source.is_muted;
        source.change_is_muted(muted);
        Main.osdWindowManager.show(-1, Gio.ThemedIcon.new(muted
            ? 'microphone-disabled-symbolic' : 'microphone-sensitivity-high-symbolic'), null, null, null);
    }

    // The player to control: one that is playing, else the first there is
    async _media(method) {
        const bus = Gio.DBus.session;
        try {
            const [names] = (await bus.call('org.freedesktop.DBus', '/org/freedesktop/DBus',
                'org.freedesktop.DBus', 'ListNames', null, null, Gio.DBusCallFlags.NONE, -1, null))
                .deepUnpack();
            const players = names.filter(n => n.startsWith('org.mpris.MediaPlayer2.'));
            let target = players[0];
            for (const p of players) {
                const [status] = (await bus.call(p, '/org/mpris/MediaPlayer2',
                    'org.freedesktop.DBus.Properties', 'Get',
                    new GLib.Variant('(ss)', ['org.mpris.MediaPlayer2.Player', 'PlaybackStatus']),
                    null, Gio.DBusCallFlags.NONE, 1000, null)).deepUnpack();
                if (status.deepUnpack() === 'Playing') {
                    target = p;
                    break;
                }
            }
            if (!target)
                return;
            await bus.call(target, '/org/mpris/MediaPlayer2', 'org.mpris.MediaPlayer2.Player',
                method, null, null, Gio.DBusCallFlags.NONE, 2000, null);
        } catch (e) {
            console.warn(`stone-desktop: media key ${method}: ${e.message}`);
        }
    }
}
