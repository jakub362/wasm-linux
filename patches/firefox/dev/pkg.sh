cd /home/claude/ff/firefox-153.9.0; . /home/claude/ff/env.sh; export MOZCONFIG=/home/claude/ff/mozconfig-ff
./mach package > /tmp/ffpkg.log 2>&1; tail -${1:-15} /tmp/ffpkg.log | cut -c1-250
