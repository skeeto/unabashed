# A program started in the background directly acts as bash's forked
# child: a failed exec or redirection there runs no ERR action and no
# set -e in the shell, functrace's DEBUG runs once for it, and an
# expansion error ends only the job, keeping the shell's EXIT trap.
set -E; trap 'echo ERR $?' ERR
/nonexistent/x & wait $!; echo "w $?"
sleep 0 >/nonexistent/dir/f & wait $!; echo "w $?"
trap - ERR; set +E
f() {
    set -T; trap 'echo "debug $BASH_COMMAND"' DEBUG
    sleep 0 &
    trap - DEBUG; set +T
}
f 2>&1; wait
bash -c 'trap "echo exit trap" EXIT; sleep ${u?} & wait $!; echo "w $?"' 2>&1
bash -ec 'trap "echo exit trap" EXIT; /nonexistent/x & wait $!; echo "w $?"' 2>&1
