# An interactive exec's program is $$, as bash's exec'd program: a
# signal sent to the shell reaches it, one the shell would ignore
# (TERM) or die of (USR1) too, but not one the shell ignores, which
# the program ignores as well.
cd /tmp
run() {
    printf '%s\n' "$@" >cmds
    bash -c 'PS1= bash -i <cmds >out 2>/dev/null; echo "s $?"' 2>/dev/null
    cat out
}
run 'exec bash -c "kill -TERM $$; sleep 1; echo alive"'
run "exec bash -c \"trap 'echo got; exit 5' USR1; kill -USR1 \$\$; sleep 1; exit 0\""
run 'trap "" USR2' 'exec bash -c "kill -USR2 $$; echo ignored"'
