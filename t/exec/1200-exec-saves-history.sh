# An interactive exec saves the history before the program starts, as
# bash's maybe_save_shell_history, once the name is found (a slash
# counts as found): set +o history doesn't stop it, and the exit that
# follows a failed exec writes only what came after.
cd /tmp
run() {
    printf '%s\n' "$@" >cmds
    rm -f h
    HISTFILE=/tmp/h PS1= bash -i <cmds >out 2>&1
    echo "s $?"
    sed '/tcsetattr/d; s/group ([0-9-]*)/group (N)/' out
    cat h; echo --
}
run 'echo one' 'exec bash -c "exit 3"'
run 'echo two' 'set +o history' 'exec bash -c "exit 4"'
run 'shopt -s histappend' 'echo two' 'exec /nonexistent/x' 'echo three' 'exit'
run 'echo four' 'exec nosuch-command' 'exit'
