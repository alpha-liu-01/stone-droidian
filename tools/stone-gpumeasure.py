#!/usr/bin/env python3
# stone-gpumeasure.py SECONDS CMD...: run CMD as droidian (through /tmp/asuser.sh) for SECONDS, and report
# the GPU's busy share and mean clock over the steady part (after 3 s), the program's KGSL memory and
# phoc's, and the program's own output lines matching "fps|frames".
import subprocess, sys, time, os, re
secs = float(sys.argv[1]); cmd = sys.argv[2:]
K = "/sys/class/kgsl/kgsl-3d0/"
def rd(p): return open(K + p).read().strip()
def mem(pid):
    d = "/sys/class/kgsl/kgsl/proc/%d/" % pid
    try: return sum(int(open(d + f).read()) for f in ("kernel", "user")) // (1 << 20), int(open(d + "imported_mem").read()) // (1 << 20)
    except OSError: return None
phoc = int(subprocess.check_output(["pgrep", "-x", "phoc"]).split()[0])
p = subprocess.Popen(["/tmp/asuser.sh"] + cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
time.sleep(3)
rd("gpubusy")  # reset the counters
clk = []; busy = tot = 0; pmem = []; phmem = []
t0 = time.time()
while time.time() - t0 < secs - 3:
    time.sleep(0.5)
    b, t = map(int, rd("gpubusy").split()); busy += b; tot += t
    clk.append(int(rd("gpuclk")) // 1000000)
    kids = subprocess.run(["pgrep", "-P", str(p.pid), "-d", " "], capture_output=True, text=True).stdout.split()
    allp = []
    todo = [p.pid] + [int(k) for k in kids]
    while todo:
        q = todo.pop(); allp.append(q)
        todo += [int(k) for k in subprocess.run(["pgrep", "-P", str(q)], capture_output=True, text=True).stdout.split()]
    m = [mem(q) for q in allp]; m = [x for x in m if x]
    if m: pmem.append(max(m))
    phmem.append(mem(phoc))
p.terminate()
try: out = p.communicate(timeout=5)[0]
except subprocess.TimeoutExpired: p.kill(); out = p.communicate()[0]
print("GPU busy %.1f %%, mean clock %d MHz" % (100.0 * busy / max(tot, 1), sum(clk) / max(len(clk), 1)))
if pmem: print("program KGSL memory %d MB (imported %d MB)" % pmem[-1])
print("phoc KGSL memory %d MB (imported %d MB)" % phmem[-1])
for l in out.splitlines():
    if re.search(r"fps|frames|FPS|UTDECK|rows tall|copying", l): print(l)
