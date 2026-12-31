"""Match guest output while allowing the interactive prompt's user and cwd."""
import re

# Both the unprivileged live session and root installer use this format.
PROMPT = rb"\[(?:\x1b\[[0-9;]*m)*[^\r\n\]]{1,400}\][#$] "

def find_marker(data, marker, start=0):
    """Return the byte offset just after a marker, or -1 if it is absent."""
    if b"pksh$ " not in marker:
        pos=data.find(marker,start)
        return pos+len(marker) if pos>=0 else -1
    before,after=marker.split(b"pksh$ ",1)
    match=re.search(re.escape(before)+PROMPT+re.escape(after),data[start:])
    return start+match.end() if match else -1
