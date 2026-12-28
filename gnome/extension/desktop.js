// SPDX-License-Identifier: GPL-2.0-or-later
// The connection to `clip` itself, for its hotkeys, its windows and pasting. All rules are in `clip`.
import {Channel} from './channel.js';

const DESKTOP = `<node><interface name="org.clip.Desktop1">
</interface></node>`;

export class Desktop {
    constructor({version, log, retryMs}) {
        this._channel = new Channel({
            name: 'org.clip.Clip', socket: 'window.sock', who: 'clip', version, log, retryMs,
            theirs: {path: '/org/clip/Window', iface: 'org.clip.Window1'},
            ours: {path: '/org/clip/Desktop', xml: DESKTOP, object: {}},
            onWelcome: () => {},
            onEnd: () => {},
        });
    }

    start() {
        this._channel.start();
    }

    stop() {
        this._channel.stop();
    }
}
