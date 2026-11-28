# A background program with plain redirections is a process of its
# own, as bash's forked child: $! is its pid. A library run once started
# it as shell code, with a virtual $!.
isreal() { [ -d /proc/$1 ] && echo real || echo virtual; }
sleep 1 >/dev/null 2>&1 &
isreal $!
: >f
sleep 1 <f &
isreal $!
sleep 1 2>&1 >/dev/null &
isreal $!
sleep 1 <<EOT &
here
EOT
isreal $!
wait

# A defined command_not_found_handle keeps them direct, unless a word
# could change the search
command_not_found_handle() { echo "nf $1"; return 127; }
sleep 1 >/dev/null &
isreal $!
LC_ALL=C sleep 1 &
isreal $!
/opt/fakes/bin/sleep 1 >/dev/null &
isreal $!
PATH=/nowhere sleep 1 & wait
nosuch & wait
echo "s $?"
wait
