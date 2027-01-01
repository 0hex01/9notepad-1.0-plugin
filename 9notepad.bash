# terminal9-reload-on-install
# Terminal9 9notepad 1.0 — text-editor window: Terminal9 pane on top,
# mousepad-style editor below (File/Edit/Document/Search/Help menus).
# Every menu item is also a pane command via `9pad` (see 9help).
_9notepad_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P) || return 1

_9notepad_terminal9() {
    if [[ ${TERMINAL9_NATIVE_PLUGIN_SUPPORTED:-} == 1 &&
            -n ${TERMINAL9_BIN:-} && -x $TERMINAL9_BIN ]]; then
        printf '%s\n' "$TERMINAL9_BIN"
        return
    fi
    local host
    for host in /usr/bin/terminal9 \
                "$HOME"/CascadeProjects/terminal9-3.9*/terminal9 \
                "$HOME"/CascadeProjects/terminal9-3.*/terminal9; do
        if [[ -f $host && -x $host ]]; then
            printf '%s\n' "$host"
            return
        fi
    done
    if [[ -n ${TERMINAL9_BINARY:-} && -x $TERMINAL9_BINARY ]]; then
        printf '%s\n' "$TERMINAL9_BINARY"
        return
    fi
    command -v terminal9 2>/dev/null
}

# One command per connection over the widget's unix socket — the pane
# learns the path from NOTEPAD_SOCKET, set by the plugin window itself.
_9notepad_rpc() {
    [[ -n ${NOTEPAD_SOCKET:-} ]] || {
        printf '9pad: not inside a 9notepad window (NOTEPAD_SOCKET unset).\n' >&2
        return 1
    }
    python3 - "$NOTEPAD_SOCKET" "$*" <<'PY'
import socket, sys
sock_path, cmd = sys.argv[1], sys.argv[2]
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.connect(sock_path)
s.sendall(cmd.encode() + b"\n")
reply = s.recv(8192).decode(errors="replace").rstrip("\n")
s.close()
print(reply)
PY
}

# 9pad <menu-item> [args] — every editor menu item is a pane command,
# e.g. `9pad save`, `9pad open foo.txt`, `9pad replace old new`.
9pad() {
    if [[ $# -eq 0 || ${1-} == help || ${1-} == --help || ${1-} == -h ]]; then
        _9notepad_rpc help 2>/dev/null || cat <<'HELP'
 9pad commands (mirror the window menus):
   new  open <f>  save  saveas <f>  reload  print  close   (File)
   undo  redo  cut  copy  paste  selectall  insert <t>   (Edit)
   wrap on|off  readonly on|off  zoom in|out|reset       (Document)
   find <t>  findnext  findprev  replace <old> <new>
   goto <line>                                          (Search)
   status  path  about                                  (state)
HELP
        return
    fi
    _9notepad_rpc "$@"
}

# Open the 9notepad window. $1 = optional file to load in the editor.
9notepad() {
    local bin plugins_dir
    bin=$(_9notepad_terminal9)
    if [[ -z $bin ]]; then
        printf '9notepad: native plugins need Terminal9 2.8.5+; set TERMINAL9_BINARY.\n' >&2
        return 127
    fi
    plugins_dir=${XDG_CONFIG_HOME:-$HOME/.config}/terminal9/plugins
    if [[ ! -f $plugins_dir/9notepad-native.so &&
          ! -f $_9notepad_dir/9notepad-native.so ]]; then
        printf '9notepad: native module not built — run: make -C %s\n' \
            "$_9notepad_dir" >&2
        return 1
    fi
    [[ -f $plugins_dir/9notepad-native.so ]] ||
        plugins_dir=$_9notepad_dir

    # Launching an editor window requires sudo authentication; a cached
    # ticket (9passwordx) satisfies this silently, otherwise it prompts.
    /usr/bin/sudo -p 'Terminal9: launch 9notepad (sudo password): ' -v || return 1

    # Inherit the spawning pane's privacy (see terminal9-native-plugin.h).
    local TERMINAL9_PANE_PRIVATE=${TERMINAL9_PANE_PRIVATE:-}
    if [[ $TERMINAL9_PANE_PRIVATE != 1 &&
          $(9private status 2>/dev/null) == *": on" ]]; then
        TERMINAL9_PANE_PRIVATE=1
    fi

    env -u TERM9_OWNER \
        TERMINAL9_WINDOW_PLUGIN=9notepad \
        TERMINAL9_NATIVE_PLUGIN_DIR="$plugins_dir" \
        TERMINAL9_WINDOW_TARGET="${1-}" \
        TERMINAL9_WINDOW_PRIVATE="$TERMINAL9_PANE_PRIVATE" \
        TERMINAL9_PANE_PRIVATE="$TERMINAL9_PANE_PRIVATE" \
        "$bin" </dev/null >/dev/null 2>&1
}

# Named scratch note: 9note shopping  ->  notes/shopping.txt under the
# plugin data dir; 9note alone opens the shared scratch.txt.
9note() {
    local dir=${XDG_DATA_HOME:-$HOME/.local/share}/terminal9/9notepad
    mkdir -p "$dir/notes" || return 1
    local target=$dir/scratch.txt
    [[ -n ${1-} ]] && target=$dir/notes/$1.txt
    9notepad "$target"
}

9edit() { 9notepad "$@"; }
9nano() { 9notepad "$@"; }

# Extra 9help section inside a 9notepad window only.
_9notepad_help_section() {
    cat <<'HELP'
 9NOTEPAD — every editor menu item is a 9pad command in this pane
   9pad new|open <f>|save|saveas <f>|reload|print|close   File menu
   9pad undo|redo|cut|copy|paste|selectall|insert <t>      Edit menu
   9pad wrap on|off|readonly on|off|zoom in|out|reset      Document menu
   9pad search|find <t>|findnext|findprev|replace <o> <n>
   9pad goto <line>                                        Search menu
   9pad status|path|about                    state + About (Help)
   9notepad [file]  open another window    9note [name]  scratch note
HELP
}
if [[ -n ${NOTEPAD_SOCKET:-} ]]; then
    case " ${TERMINAL9_9HELP_SECTIONS[*]-} " in
        *" _9notepad_help_section "*) ;;
        *) TERMINAL9_9HELP_SECTIONS+=(_9notepad_help_section) ;;
    esac
fi
9help() {
    command terminal9 9help "$@"
    local fn
    for fn in ${TERMINAL9_9HELP_SECTIONS[@]-}; do
        declare -F "$fn" >/dev/null 2>&1 && "$fn"
    done
}
