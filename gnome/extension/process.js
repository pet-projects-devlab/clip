// SPDX-License-Identifier: GPL-2.0-or-later
// What a process runs. Of its command line, which may hold a password, nothing else is ever read.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

const LONGEST_START = 4096; // of a command line, up to the end of the program file

function nameIn(path) {
    return path.slice(path.lastIndexOf('/') + 1);
}

// The arguments one after another, read letter by letter so that nothing behind them gets into the memory.
function* argumentsOf(file) {
    const stream = Gio.File.new_for_path(file).read(null);
    try {
        let letters = [];
        for (let i = 0; i < LONGEST_START; ++i) {
            const [letter] = stream.read_bytes(1, null).toArray();
            if (letter === undefined)
                return;
            if (letter !== 0) {
                letters.push(letter);
                continue;
            }
            yield new TextDecoder().decode(new Uint8Array(letters));
            letters = [];
        }
    } finally {
        stream.close(null);
    }
}

export function fileRunByMono(commandLine) {
    const all = argumentsOf(commandLine);
    try {
        all.next(); // Mono itself
        for (let next = all.next(); !next.done; next = all.next()) {
            if (next.value === '--config')
                all.next();
            else if (!next.value.startsWith('-'))
                return nameIn(next.value).replace(/\.exe$/i, '');
        }
        return '';
    } finally {
        all.return();
    }
}

// {name, isRunByMono}: the name of the file that runs, or with Mono that of the program file without ".exe". An empty one
// if it cannot be known: the process has ended, or forbids it.
export function runningProgram(pid) {
    const unknown = {name: '', isRunByMono: false};
    if (!(pid > 0))
        return unknown;
    try {
        const name = nameIn(GLib.file_read_link(`/proc/${pid}/exe`)).replace(/ \(deleted\)$/, '');
        if (!/^mono(-|$)/.test(name))
            return {name, isRunByMono: false};
        const file = fileRunByMono(`/proc/${pid}/cmdline`);
        return {name: file, isRunByMono: file !== ''};
    } catch {
        return unknown;
    }
}
