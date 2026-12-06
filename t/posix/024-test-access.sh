# test -r, -w and -x ask the system, as bash's faccessat(AT_EACCESS)
# does, not the mode bits: these agree as an ordinary user. A file
# without permissions, one with only some, a directory searchable or
# not, a link to each, a missing file, a descriptor, and /proc's.
: >none; chmod 000 none
: >ro; chmod 444 ro
: >wo; chmod 200 wo
printf '#!/bin/sh\n' >xo; chmod 100 xo
mkdir d nd; chmod 000 nd
ln -s ro lro; ln -s nowhere dangling
for f in none ro wo xo d nd lro dangling missing /dev/fd/1 /dev/null /proc/self/status /proc/self/fd; do
    r=- w=- x=-
    test -r "$f" && r=r
    [ -w "$f" ] && w=w
    [[ -x $f ]] && x=x
    echo "$f $r$w$x"
done
chmod 700 nd
