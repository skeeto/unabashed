# A signal the shell takes as doing nothing, untrapped, does not
# interrupt wait: QUIT, which bash ignores, WINCH, and in an
# interactive shell TERM. A trapped one still does, with 128+N.
cd /tmp
w() { sleep 1 & p=$!; (sleep .2; kill -$1 $$) & wait $p; echo "w=$?"; wait; }
w QUIT
w WINCH
trap 'echo quit' QUIT
w QUIT
trap - QUIT
printf '%s\n' ' sleep 1 & p=$!; (sleep .2; kill -TERM $$) & wait $p; echo "w=$?"' \
    ' sleep 1 & p=$!; (sleep .2; kill -QUIT $$) & wait $p; echo "w=$?"' >cmds
PS1= bash --norc -i <cmds 2>/dev/null
echo "s $?"
