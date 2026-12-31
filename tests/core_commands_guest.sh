# Run under pksh in the diagnostic image.
fail() {
    echo "corecmdcheck: FAIL $1"
    exit 1
}
corehttpcheck || fail http
ps -a > /tmp/core-ps || fail ps
grep init /tmp/core-ps > /tmp/core-match || fail ps-name
top -b -n 1 > /tmp/core-top || fail top
grep Tasks /tmp/core-top > /tmp/core-match || fail top-output
mount > /tmp/core-mount || fail mount
grep / /tmp/core-mount > /tmp/core-match || fail mount-output
sudo -n id > /tmp/core-id || fail sudo
grep 'uid=0' /tmp/core-id > /tmp/core-match || fail sudo-identity
mkdir -p /tmp/core-check/src/sub || fail mkdir
echo 'alpha beta' > /tmp/core-check/src/file || fail echo
cp -a /tmp/core-check/src /tmp/core-check/copy || fail cp
grep -r beta /tmp/core-check/copy > /tmp/core-match || fail grep
find /tmp/core-check/copy -type f -name file > /tmp/core-find || fail find
chmod 600 /tmp/core-check/copy/file || fail chmod
chown 1000:1000 /tmp/core-check/copy/file || fail chown
mv /tmp/core-check/copy/file /tmp/core-check/copy/renamed || fail mv
cat /tmp/core-check/copy/renamed > /tmp/core-check/text || fail cat
gzip -c /tmp/core-check/text > /tmp/core-check/text.gz || fail gzip
gzip -dc /tmp/core-check/text.gz > /tmp/core-check/unpacked || fail gunzip
cmp /tmp/core-check/text /tmp/core-check/unpacked || fail gzip-data
cd /tmp/core-check || fail cd
tar -czf files.tar.gz src || fail tar-create
mkdir out || fail mkdir-out
cd out || fail cd-out
tar -xzf ../files.tar.gz || fail tar-extract
cmp ../src/file src/file || fail tar-data
cd /tmp || fail cd-tmp
rm -r /tmp/core-check || fail rm
rm /tmp/core-ps /tmp/core-top /tmp/core-mount /tmp/core-id /tmp/core-match /tmp/core-find || fail cleanup
echo 'corecmdcheck: PASS'
