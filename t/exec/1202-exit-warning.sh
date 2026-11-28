# Asked to exit with stopped jobs, or running ones under checkjobs, an
# interactive shell says so and stays, as bash's exit_or_logout: an
# exit (or the end of input) right after jobs, exit or logout goes
# ahead. A command between counts only where bash's parent runs it: not
# an assignment alone, nor a pipeline. checkjobs also lists the jobs on
# stdout, and warns without job control too. PROMPT_COMMAND and a DEBUG
# trap leave the last command as it was. A logout function runs its
# builtin after the call, so each logout warns again.
cd /tmp
run() {
    printf '%s\n' "$@" >cmds
    PS1= bash $opts -i <cmds >out 2>err
    echo "s $?"
    sed 's/\] [0-9][0-9]*$/] PID/' out
    echo "stderr:"
    sed '/tcsetattr/d; s/\] [0-9][0-9]*$/] PID/; s/group ([0-9-]*)/group (N)/' err
    echo --
}
opts=--norc
stop='set -m; sleep 30 & kill -STOP $!; sleep .1'
run "$stop" 'exit' 'echo stayed' 'exit' 'echo left'
run "$stop" 'exit' 'true' 'exit' 'echo stayed' 'exit' 'exit' 'echo left'
run "$stop" 'exit' 'x=1' 'exit' 'echo left'
run "$stop" 'exit' 'true | true' 'exit' 'echo left'
run "$stop" 'jobs >/dev/null' 'exit' 'echo left'
run "$stop" 'command jobs >/dev/null' 'exit' 'echo left'
run "$stop" 'echo end'
run "$stop" 'exit 5' 'echo stayed $?'
running='shopt -s checkjobs; sleep 2 &'
run "$running" 'exit' 'echo stayed' 'exit' 'echo left'
run "$running" 'jobs' 'exit' 'echo left'
run "$running" 'PROMPT_COMMAND=:' 'jobs' 'exit' 'echo left'
run "$running" 'trap : DEBUG' 'jobs' 'exit' 'echo left'
run 'sleep 2 &' 'exit' 'echo left'
opts='--noprofile -l'
run 'logout() { builtin logout "$@"; }' "$stop" 'logout' 'logout' 'exit' \
    'echo left'
