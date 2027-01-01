# pastes the commands in a Command Prompt that has a real console, as a user does
import sys, threading
from winpty import PtyProcess

text, folder, out = sys.argv[1:4]
lines = open(text, encoding='utf-8').read().split('\n')
p = PtyProcess.spawn('cmd.exe /d', cwd=folder, dimensions=(200, 400))
seen = []

def read():
    try:
        while True:
            seen.append(p.read(4096))
    except EOFError:
        pass

t = threading.Thread(target=read, daemon=True)
t.start()
p.write('\r'.join(lines) + '\r')
t.join(150)
ended = not t.is_alive()
if not ended:
    p.terminate(force=True)
open(out, 'w', encoding='utf-8').write(''.join(seen))
sys.exit(0 if ended else 1)
