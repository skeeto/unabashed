== stdout 3944
s 0
stayed
left
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
set -m; sleep 30 & kill -STOP $!; sleep .1
[1] PID

[1]+  Stopped                    sleep 30
exit
exit
There are stopped jobs.
echo stayed
exit
exit
There are stopped jobs.
echo left
exit
There are stopped jobs.
exit
--
s 1
stayed
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
set -m; sleep 30 & kill -STOP $!; sleep .1
[1] PID

[1]+  Stopped                    sleep 30
exit
exit
There are stopped jobs.
true
exit
exit
There are stopped jobs.
echo stayed
exit
exit
There are stopped jobs.
exit
exit
--
s 0
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
set -m; sleep 30 & kill -STOP $!; sleep .1
[1] PID

[1]+  Stopped                    sleep 30
exit
exit
There are stopped jobs.
x=1
exit
exit
--
s 0
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
set -m; sleep 30 & kill -STOP $!; sleep .1
[1] PID

[1]+  Stopped                    sleep 30
exit
exit
There are stopped jobs.
true | true
exit
exit
--
s 0
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
set -m; sleep 30 & kill -STOP $!; sleep .1
[1] PID

[1]+  Stopped                    sleep 30
jobs >/dev/null
exit
exit
--
s 0
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
set -m; sleep 30 & kill -STOP $!; sleep .1
[1] PID

[1]+  Stopped                    sleep 30
command jobs >/dev/null
exit
exit
--
s 0
end
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
set -m; sleep 30 & kill -STOP $!; sleep .1
[1] PID

[1]+  Stopped                    sleep 30
echo end
exit
There are stopped jobs.
exit
--
s 0
stayed 1
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
set -m; sleep 30 & kill -STOP $!; sleep .1
[1] PID

[1]+  Stopped                    sleep 30
exit 5
exit
There are stopped jobs.
echo stayed $?
exit
There are stopped jobs.
exit
--
s 0
[1]+  Running                    sleep 2 &
stayed
[1]+  Running                    sleep 2 &
left
[1]+  Running                    sleep 2 &
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
shopt -s checkjobs; sleep 2 &
[1] PID
exit
exit
There are running jobs.
echo stayed
exit
exit
There are running jobs.
echo left
exit
There are running jobs.
exit
--
s 0
[1]+  Running                    sleep 2 &
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
shopt -s checkjobs; sleep 2 &
[1] PID
jobs
exit
exit
--
s 0
[1]+  Running                    sleep 2 &
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
shopt -s checkjobs; sleep 2 &
[1] PID
PROMPT_COMMAND=:
jobs
exit
exit
--
s 0
[1]+  Running                    sleep 2 &
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
shopt -s checkjobs; sleep 2 &
[1] PID
trap : DEBUG
jobs
exit
exit
--
s 0
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
sleep 2 &
[1] PID
exit
exit
--
s 1
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
logout() { builtin logout "$@"; }
set -m; sleep 30 & kill -STOP $!; sleep .1
[1] PID

[1]+  Stopped                    sleep 30
logout
There are stopped jobs.
logout
There are stopped jobs.
exit
logout
--

== stderr 0

== merged 3944
s 0
stayed
left
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
set -m; sleep 30 & kill -STOP $!; sleep .1
[1] PID

[1]+  Stopped                    sleep 30
exit
exit
There are stopped jobs.
echo stayed
exit
exit
There are stopped jobs.
echo left
exit
There are stopped jobs.
exit
--
s 1
stayed
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
set -m; sleep 30 & kill -STOP $!; sleep .1
[1] PID

[1]+  Stopped                    sleep 30
exit
exit
There are stopped jobs.
true
exit
exit
There are stopped jobs.
echo stayed
exit
exit
There are stopped jobs.
exit
exit
--
s 0
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
set -m; sleep 30 & kill -STOP $!; sleep .1
[1] PID

[1]+  Stopped                    sleep 30
exit
exit
There are stopped jobs.
x=1
exit
exit
--
s 0
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
set -m; sleep 30 & kill -STOP $!; sleep .1
[1] PID

[1]+  Stopped                    sleep 30
exit
exit
There are stopped jobs.
true | true
exit
exit
--
s 0
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
set -m; sleep 30 & kill -STOP $!; sleep .1
[1] PID

[1]+  Stopped                    sleep 30
jobs >/dev/null
exit
exit
--
s 0
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
set -m; sleep 30 & kill -STOP $!; sleep .1
[1] PID

[1]+  Stopped                    sleep 30
command jobs >/dev/null
exit
exit
--
s 0
end
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
set -m; sleep 30 & kill -STOP $!; sleep .1
[1] PID

[1]+  Stopped                    sleep 30
echo end
exit
There are stopped jobs.
exit
--
s 0
stayed 1
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
set -m; sleep 30 & kill -STOP $!; sleep .1
[1] PID

[1]+  Stopped                    sleep 30
exit 5
exit
There are stopped jobs.
echo stayed $?
exit
There are stopped jobs.
exit
--
s 0
[1]+  Running                    sleep 2 &
stayed
[1]+  Running                    sleep 2 &
left
[1]+  Running                    sleep 2 &
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
shopt -s checkjobs; sleep 2 &
[1] PID
exit
exit
There are running jobs.
echo stayed
exit
exit
There are running jobs.
echo left
exit
There are running jobs.
exit
--
s 0
[1]+  Running                    sleep 2 &
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
shopt -s checkjobs; sleep 2 &
[1] PID
jobs
exit
exit
--
s 0
[1]+  Running                    sleep 2 &
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
shopt -s checkjobs; sleep 2 &
[1] PID
PROMPT_COMMAND=:
jobs
exit
exit
--
s 0
[1]+  Running                    sleep 2 &
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
shopt -s checkjobs; sleep 2 &
[1] PID
trap : DEBUG
jobs
exit
exit
--
s 0
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
sleep 2 &
[1] PID
exit
exit
--
s 1
stderr:
bash: cannot set terminal process group (N): Inappropriate ioctl for device
bash: no job control in this shell
logout() { builtin logout "$@"; }
set -m; sleep 30 & kill -STOP $!; sleep .1
[1] PID

[1]+  Stopped                    sleep 30
logout
There are stopped jobs.
logout
There are stopped jobs.
exit
logout
--

== status 0
