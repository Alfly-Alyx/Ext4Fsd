#!/bin/bash
# crypt.sh key | lock DIR COUNT | unlock DIR : passes files between the jobs of a run without leaving them readable
set -eu; export MSYS_NO_PATHCONV=1; API=repos/$GITHUB_REPOSITORY/actions/runs/$GITHUB_RUN_ID
names() { gh api "$API/artifacts?per_page=100" --jq '.artifacts[].name' | tr -d '\r' || true; }
case $1 in
  key) (umask 077; openssl req -x509 -newkey rsa:3072 -nodes -days 2 -subj /CN=vm -keyout ~/vm.key -out key.crt 2>/dev/null);;
  lock) for t in $(seq 1 180); do n=$(names | grep -c '^key-' || true); [ "$n" -ge "$3" ] && break; sleep 30; done; echo "$n keys"
    mkdir keys; gh run download "$GITHUB_RUN_ID" -R "$GITHUB_REPOSITORY" -p 'key-*' -D keys
    tar -cf plain.tar "$2"; openssl cms -encrypt -binary -stream -aes256 -outform DER -in plain.tar -out locked.cms keys/*/key.crt; rm plain.tar; ls -l locked.cms;;
  unlock) for t in $(seq 1 240); do names | grep -qx locked && break
      gh api "$API/jobs?per_page=100" --jq '.jobs[]|select(.name=="build")|.conclusion' | grep -q 'failure\|cancelled' && { echo 'the build failed'; exit 1; }; sleep 30; done
    gh run download "$GITHUB_RUN_ID" -R "$GITHUB_REPOSITORY" -n locked -D lk
    openssl cms -decrypt -binary -inform DER -in lk/locked.cms -inkey ~/vm.key -out plain.tar; tar -xf plain.tar; rm -r plain.tar lk; ls "$2";;
esac
