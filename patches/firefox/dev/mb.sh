cd /home/claude/ff/firefox-153.9.0; . /home/claude/ff/env.sh; export MOZCONFIG=/home/claude/ff/mozconfig-ff
./mach build > /tmp/ffb.log 2>&1; grep -v "clang ->" /tmp/ffb.log | grep " E " | head -${1:-12} | cut -c1-220
