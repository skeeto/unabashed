# A background script without #! with a redirection runs as shell code,
# its redirection made once: under set -C a second open would fail.
printf 'echo in script\n' >noshebang
chmod +x noshebang
set -C
./noshebang >out &
wait $!
echo "s $?"
cat out
./noshebang >out &
wait $!
echo "s $?"
