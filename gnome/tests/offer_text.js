// offer_text.js TEXT: puts it on the clipboard, prints "offered" and keeps it there until this program is ended.
import GLib from 'gi://GLib';
import System from 'system';

import {Offer} from './offer.js';

Offer.of({'text/plain;charset=utf-8': ARGV[0]}).then(() => print('offered'), error => {
    printerr(`offer_text.js: ${error.message}`);
    System.exit(1);
});
GLib.MainLoop.new(null, false).run();
