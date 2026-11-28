== stdout 925
s 3
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
echo one
one
exec bash -c "exit 3"
echo one
exec bash -c "exit 3"
--
s 4
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
echo two
two
set +o history
exec bash -c "exit 4"
echo two
set +o history
--
s 0
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
shopt -s histappend
echo two
two
exec /nonexistent/x
bash: /nonexistent/x: No such file or directory
echo three
three
exit
exit
shopt -s histappend
echo two
exec /nonexistent/x
echo three
exit
--
s 127
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
echo four
four
exec nosuch-command
bash: exec: nosuch-command: not found
exit
exit
echo four
exec nosuch-command
exit
--

== stderr 0

== merged 925
s 3
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
echo one
one
exec bash -c "exit 3"
echo one
exec bash -c "exit 3"
--
s 4
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
echo two
two
set +o history
exec bash -c "exit 4"
echo two
set +o history
--
s 0
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
shopt -s histappend
echo two
two
exec /nonexistent/x
bash: /nonexistent/x: No such file or directory
echo three
three
exit
exit
shopt -s histappend
echo two
exec /nonexistent/x
echo three
exit
--
s 127
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
echo four
four
exec nosuch-command
bash: exec: nosuch-command: not found
exit
exit
echo four
exec nosuch-command
exit
--

== status 0
