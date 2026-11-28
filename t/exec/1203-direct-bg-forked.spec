== stdout 184
ERR 127
w 127
ERR 1
w 1
debug sleep 0
debug trap - DEBUG
bash: line 1: u: parameter not set
exit trap
w 127
exit trap
bash: line 1: /nonexistent/x: No such file or directory
exit trap

== stderr 116
bash: line 6: /nonexistent/x: No such file or directory
bash: line 7: /nonexistent/dir/f: No such file or directory

== merged 300
bash: line 6: /nonexistent/x: No such file or directory
ERR 127
w 127
bash: line 7: /nonexistent/dir/f: No such file or directory
ERR 1
w 1
debug sleep 0
debug trap - DEBUG
bash: line 1: u: parameter not set
exit trap
w 127
exit trap
bash: line 1: /nonexistent/x: No such file or directory
exit trap

== status 127
