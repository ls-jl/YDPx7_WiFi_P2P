# PenMesh v1

PenMesh is an IPv4-over-raw-802.11 offline mesh for the BES2600 dictionary pen.
It uses Public Vendor-Specific Action frames, symmetric ETX links, flooded link-state advertisements,
Dijkstra routing, per-hop software acknowledgements, and a `penmesh0` TUN interface.
Neighbor RSSI is decoded from radiotap, smoothed with an EWMA, and published to
the dashboard once per fresh HELLO through the `linkStats` event.

Because monitor-only BES2600 has no populated station table, every Action frame uses
broadcast 802.11 addresses. The PenMesh reserved header bytes carry the logical
next-hop MAC; receivers filter that value in user space and return software ACKs.

## Safety and prerequisites

Starting the mesh switches the pen to monitor-only mode and intentionally releases
the managed Wi-Fi connection. Keep USB ADB available. `Prepare mesh` loads the
daemon, kernel modules, and regulatory database directly from the unpacked AMR
assets without copying them to a persistent runtime directory. It loads `tun.ko`
when needed, loads `bes2600-txfix2.ko monitor_tx=1`, creates active `mon0`, and selects channel 149.
It starts the daemon with TX disabled; `Enable TX` begins HELLO/LSA transmission.

The daemon uses `/tmp/penmesh` for its socket and transient identity state. It does
not start at boot. It survives closing the UI, but the miniapp must be opened once
after each reboot. Updating the AMR atomically changes the next resources loaded;
no stale daemon or module binaries are installed under `/userdisk/penmesh`.

## Build

The checked-in CMake project builds three ARM64 Linux products: `penmeshd`,
`penmeshctl`, and `libjsapi_penmesh.so`. `tools/build_native_remote.sh` documents
the repeatable SSH-key-based build. Do not commit server passwords.

Host protocol tests:

```sh
cmake -S jsapi -B /tmp/penmesh-build -DBUILD_TESTING=ON
cmake --build /tmp/penmesh-build
ctest --test-dir /tmp/penmesh-build --output-on-failure
```

Package with `npm run build:bin`. The AMR must contain the flat JSAPI library,
the SKU library, and all files below `assets/penmesh/`.

## Device diagnostics

```sh
./penmeshctl getStatus /tmp/penmesh/penmesh.sock
./penmeshctl getNeighbors /tmp/penmesh/penmesh.sock
./penmeshctl getTopology /tmp/penmesh/penmesh.sock
./penmeshctl getRoutes /tmp/penmesh/penmesh.sock
```

Phase 0 Action-frame reliability must be measured on at least two physical pens
before treating the transport as production-ready. The AP+STA figures in
`wifi_5g_investigation.md` are not Action-frame measurements.
