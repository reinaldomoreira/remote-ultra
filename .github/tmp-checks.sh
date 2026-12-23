#!/usr/bin/env bash
# TEMPORARY: each test fails without its code, and what the new buttons look like
set -u
cd moonlight-qt
R=app/remote_ultra
bad=0
mutate() { # name, file, sed
  cp "$2" /tmp/orig
  sed -i "$3" "$2"
  cmp -s "$2" /tmp/orig && { echo "MUTATION $1: sed changed nothing"; bad=1; }
  if xvfb-run -a bash tests/remote_ultra/run.sh > /tmp/mut.log 2>&1; then echo "MUTATION $1: NOT CAUGHT"; bad=1
  else echo "MUTATION $1:"; grep -E '^FAIL!|error:' /tmp/mut.log | sort -u | head -8; grep -q '^FAIL!' /tmp/mut.log || { bad=1; tail -20 /tmp/mut.log; }; fi
  cp /tmp/orig "$2"
}
I=$R/settingsimport.cpp
mutate forgets-unsaved $I 's/new QSettings(QCoreApplication::instance());//'
mutate no-mark $I 's/ours.setValue(UNFINISHED, true);//'
exit $bad
