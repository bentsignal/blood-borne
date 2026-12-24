# Online play in Blood

Online play came from `old/gpu/bbnet/`: shadPS4's network, NP and shadNet code with our changes, 64,033 lines of C++. This file
says what of it was needed, how the parts hang together, how they are tested without the internet, how to try it for real,
and what is left. `PORTING.md` has the rules of all ports.

**In short.** Pieces 1 to 19 are done: **all 165 functions the game imports from this side are Blood** (`net/`), and so is what
is known of the game. The router is asked by `net/router.blood` through miniupnpc, a C library in `bbhost.dll`. Nothing of
`bbnet` is built for the game any more, and 47 DLLs of abseil, protobuf and
libssl are gone from it, which were loaded at every start, offline too.

**No real server has been asked and nobody has played with it.** Offline none of this code runs, and Blood's launcher always
starts offline (`launcher/play.blood` sets `BB_ONLINE=0`). What is left is an evening of two people playing ("Trying it for
real"), and then a page in the launcher (piece 20).

## Rules on top of the others

For whoever changes something here.

- **Never connect to a real server, never make an account.** All tests run against servers of our own on 127.0.0.1.
- **Bind to 127.0.0.1 only**, or Windows asks the user about the firewall. The search for a router is a multicast and makes it
  ask too: `BB_UPNP_URL` goes without. The socket between players binds to 0.0.0.0 unless `BB_P2P_ADDRESS=127.0.0.1` is set
  (`net/transport_p2p.blood`): set it in every test that starts it. The original's `StartLocked` in `net_p2p.cpp` does not know
  it: never run that. `Transport::Create` takes the address as an argument and is fine.
- **The code falls back to a real server** (`https://ss4.scej-network.jp:20443`) for an address without a scheme, unless
  `BB_SERVER_INFO_URL` says another; `sceNetCtl` and UPnP ask for public addresses. So every process of a test sets
  `BB_SERVER_INFO_URL=http://127.0.0.1:1/ss.info`, `BB_P2P_ADDRESS=127.0.0.1`, `BB_UPNP=0`,
  `BB_UPNP_URL=http://127.0.0.1:1/` and `BB_SHADNET_SERVER=127.0.0.1:PORT` before anything else runs: `SAFE` in `net_tests/main.blood`.
- What comes from a server or another player is not to be trusted, sizes above all: Blood traps, and a trap ends the game.
  Look at every length before it is used, also where the C++ does not.

## What is where

| | |
|---|---|
| `net/` | the package. `all.blood` lists the pieces, `memory.blood` gives each its block of variables, `log.blood` writes the original's log lines |
| `net/messages.blood` | all 102 messages of shadNet's protocol, made by `blood run net_gen.main` from the original's `shadnet.proto` with Blood's own `proto` package. 30,600 random and broken ones: the same bytes, the same refused |
| `net/layout_game.blood` | where the fields of the 162 structures lie that cross to the game (`NET_...`, `CTL_...`, `HTTP_...`, `NP_...`, `M2_...` for matching, `SIG_...`, `SCORE_...`, `WEB_...`), from the compiler, by `tools/layout.py net/layouts/game.txt` |
| `net/packet.blood`, `net/sock.blood` | shadNet's packet header; Windows' sockets with what a client needs |
| `net/probe.blood` | the example, a whole file moved: `shadnet/server_probe.cpp`, with `net_tests/probe.blood`, `net_tests/ref/probe.cpp` |
| `net/http.blood`, `net/http_send.blood`, `net/http_url.blood` | piece 8: the game's 24 `sceHttp` and 2 `sceSsl` functions over WinHTTP |
| `net/web_api.blood` | piece 9: the game's 17 `sceNpWebApi` functions over piece 8 |
| `net/client.blood` | piece 10: the connection to the shadNet server |
| `net/handler.blood` | piece 11: signs in, keeps the player signed in, notes which request waits for which reply, and hands on what comes |
| `net/game.blood` | piece 19: the game's serial, title and communication ids (`npbind.dat`), as the loader reads them |
| `net/score.blood` | piece 13: the game's 14 functions for score boards and their replies |
| `net_tests/talk.blood` | the shadNet server of the tests: plays a script, notes what it hears, serves several at once. Its header says how to use it |
| `net/codec.blood`, `net/stream.blood`, `net/transport.blood`, `net/transport_p2p.blood` | pieces 1, 2 and 7: packets and keys, streams, the UDP socket between players with everything on it. `net/objects_peer.blood` gives its sockets the ids of piece 4 |
| `net/pc.blood`, `net/netctl.blood`, `net/resolver.blood` | piece 5: this PC's addresses, `sceNetCtl`, names to addresses |
| `net/manager.blood`, `net/auth.blood`, `net/lookup.blood` | piece 12: the player's account, the ticket for the game's web server, who a name is |
| `net/signaling.blood`, `net/signaling_calls.blood`, `net/signaling_rooms.blood` | pieces 14 and 15: how two players find each other, the game's 7 functions for it, and what it needs of the rooms |
| `net/rooms.blood`, `net/room_requests.blood`, `net/room_answers.blood`, `net/room_contexts.blood`, `net/room_cache.blood` | pieces 16 to 18: the game's 27 matching functions, what goes to the server and comes back, the trees for the game's callbacks and the thread that calls them, and what is known of the rooms |
| `net_tests/shadnet.blood` | a small shadNet server on 127.0.0.1: both sides can sign in, and look players up |
| `net/translate*.blood`, `net/objects*.blood`, `net/net.blood`, `net/net_options.blood` | pieces 3, 4 and 6: the console's numbers as Windows', ids for sockets, epolls and lookups, and the game's 35 `sceNet` functions on them |
| `net_tests/` | Blood and C++ on the same input in one process, with servers on 127.0.0.1 (`loopback.blood`); compares results and log lines. `doors.blood` gives the original's C++ what it asks of Blood |
| `net_tests/together.blood`, `net_tests/players.blood` | **the whole**: two players in two processes, both Blood, and a shadNet server for several. They sign in, write and read scores, find each other's room, shake hands, send datagrams and 300,000 bytes of stream each way, leave and end |
| `net/router.blood` | opens the port on the router: `net_upnp.cpp`, with miniupnpc for the protocol |
| `net_tests/router.blood` | a router on 127.0.0.1 for it, and how a process ends that has asked one |

## Building and testing

`host/build.sh` builds the game's `bbhost.dll` without `bbnet`. The tests compare with the original, so they need it:
`host/build.sh refs` builds it too, for `host/quick.sh ref`, `gpuref` and `netref`. Its libraries are in `out/host/libs-refs.txt`.

    # after the exports of PORTING.md; $BB is a checkout where `host/build.sh refs` has run
    $MAIN/.local/toolchain/sh.sh "BB_BUILT=$BB bash host/quick.sh"          # out/bin/bbhost.dll
    $MAIN/.local/toolchain/sh.sh "BB_BUILT=$BB bash host/quick.sh netref"   # out/ref/bbnetref.dll
    blood build net_tests.main -o out/bin/net-tests.exe --release
    (cd out/bin && ./net-tests.exe ../ref/bbnetref.dll probe)          # no name: all but the `_slow` ones, 5 minutes

`BB_NET_TEST_SHOW=1` prints what a case did. The two players of `together` write to `out/net-test/NAME.log`.

A piece is `net/x.blood`, two lines in `net/all.blood`, `net_tests/x.blood`, two lines in `net_tests/main.blood`,
`net_tests/ref/x.cpp`. The line number in a log line is that of the macro's **last** line. Private
names begin with the piece's name: all pieces and the 102 messages share the namespace `net`.

**The game's functions.** A piece that has a function the game imports lists it in `net.imports()` (`guest.Import`, as in
the runtime). In an online launch the loader takes it from there, in an offline one from `runtime/services.blood`:
`BB_ONLINE=1 bb-tests.exe bbref.dll services` compares who has which with the original. The threads that run the game's callbacks
come from the runtime (`runtime_thread_spawn`).

## What there was

| | lines | |
|---|---|---|
| compiled, reached by the game online | 21,800 | code of functions; counted from the 165 imports and the start |
| compiled, not reached | 18,000 | whole files: `http2`, `ssl`, `np_party`, `np_partner`, `np_tus`, `np_web_api2/`, `np_handler_invitation`; most of `net_kernel`, `np_handler_tus`, `np_utility`; stubs of functions the game does not import in all others |
| never compiled | 3,900 | `np_trophy`, `trophy_ui`, `np_commerce/`, `np_profile_dialog/`, `np_sns_facebook_dialog`: Blood has its own |
| declarations, tables, comments | 20,300 | |
| *not counted above:* generated by protoc | 90,267 | `net/messages.blood` |
| *in `third_party/`:* cpp-httplib, wepoll | 22,500 | see "Libraries" |

**165 of the game's imports are this side's**: 35 `sceNet`, 6 `sceNetCtl`, 24 `sceHttp`, 2 `sceSsl`, 20 of `sceNp` itself, 2 to
compare names, 4 `sceNpAuth`, 27 `sceNpMatching2`, 7 `sceNpSignaling`, 14 `sceNpScore`, 7 `sceNpLookup`, 17 `sceNpWebApi`. Every
one has an online version in `net/` and an offline one in `runtime/services.blood`. Trophies, the shop and the profile
dialog stay with the runtime in both.

**Offline**, all that runs is `net.game` ("Co-op: CUSA03173, NP communication id ...") and `net.start`, which ends at once.

## How it hangs together

With the original's names of files; Blood's are in the table above, and hang together in the same way.

```
the game
 ├ sceNet ........ net.cpp ── net_translate ── guest_net ── host_net ── Windows, wepoll
 │                    │                            └── p2p_transport ── p2p_tcp, p2p_codec ── p2p_crypto
 │                    ├ net_resolver, net_log                ▲
 │                    └ net_p2p, net_p2p_ioctl ──────────────┘◄────────────┐
 ├ sceNetCtl ..... netctl ── net_util, net_ctl_obj                         │ (signaling's packets use
 ├ sceHttp ....... http.cpp ── httplib, OpenSSL, zlib                      │  the same UDP socket)
 ├ sceNpWebApi ... np_web_api ── np_web_api_internal ── http.cpp           │
 ├ sceNpScore .... np_score ── np_handler_score ─┐                         │
 ├ sceNp, Auth, Lookup ... np_manager, ... ──────┤                         │
 │                                          np_handler ── client ── TCP to the shadNet server
 ├ sceNpMatching2  np_matching2 ── _internal, _mm┘          ▲              │
 │                    └── _signaling ── signaling_handler ──┴──────────────┤
 └ sceNpSignaling  np_signaling, _helpers ── _state, _transport ───────────┘
```

From outside come only the game's calls, and the loader's `net.open`, `net.game` and `net.start`. `NpHandler` was one object that
owned nearly all NP state, matching's and signaling's too; in Blood each piece has its own.

**Threads**

| thread | does | calls the game? |
|---|---|---|
| ShadNet:Connect | up to 4 attempts, 1 s apart doubling to 8 s; then ends | no |
| ShadNet:Reader | reads packets and calls the handlers in place | no: it queues |
| ShadNet:Writer | sends the queue; keeps alive after 60 s of silence | no |
| the handler's worker, the handler's grace | reconnects lost users; tells the game "signed out" only if that takes too long | no |
| P2P transport | the one UDP socket: receives, runs the timers of all its TCP connections | no |
| signaling runtime | every 5 ms: packets, handshakes, pings to peers; now and then its address to the server | no |
| signaling activation | asks the server for a peer's address (waits for the reply, so it has its own thread) | no |
| "SceNpMatching2Ex", signaling's dispatcher | **guest threads**: they call the game's callbacks for rooms and peers | yes |
| one for each HTTP request, one for each name lookup | the work, then ends | no |
| the router's two | look for the router; wait for that and open the port | no |
| the game's own | everything else. State changes of NP and NetCtl reach the game only inside `sceNpCheckCallback` and `sceNetCtlCheckCallback` | |

**State.** Every piece has a block of variables (`memory.blood`) behind its own locks. **At most** 128 sockets.
**No lock is held while the game's code runs or the server is asked.** The orders:

- the handler: `H_SIGN_LOCK`, `H_PENDING_LOCK`, `H_CLIENTS_LOCK`. What other pieces do with a reply is called with none held.
- `SG_LOCK` (signaling), then matching's contexts, its cache of rooms, its events.
- `SCORE_LOCK` before the handler's. The lookup's is never held while the handler is called.

`sceNetErrnoLoc` and the last web API error are thread locals (`guest.Kernel.fls_*`).

**What the game gets.** Ids (`s32`) for all objects, never addresses. Out parameters in its own memory, written by the
reader thread in the case of scores: the request keeps the game's pointers until the reply. Callbacks with a tree of
structures (`layout_game.blood`) that live until the callback returns; Blood builds one in a single block, freed after the
call. Everything is little endian but addresses and ports in `sockaddr`.

## The protocols

**The shadNet server**, plain TCP (port 31313 unless the setting says another), little endian. The header is in
`net/packet.blood`. The server speaks first: ServerInfo with a `u32` version, which must be 1. A packet has at most 8 MiB.

| packet | body |
|---|---|
| request | `u32` length, message. Scores and trophies have the 12 bytes of the communication id before it |
| reply | `u8` error, then `u32` length and message if there is one. Its number is the request's |
| notification | `u32` length, message |
| notification 17, a web API event | fields, each behind a `u32` length: service, `u32` label, type, data, from, to, then a count of at most 256 pairs of texts, two `u64` accounts |

Sign-in: Login (0), GetToken (39), GetServerFeatures (12), SetClientVersion (13), each after the reply to the one before.
Then in any order: scores 30 to 38, lookup 41, rooms 100 to 116. Notifications: friends 5 to 8, room event 10, room message 11,
service refused 18, client refused 19, "somebody wants to connect to you" 100. Limits: 10 s to connect, 30 s to sign in. The
password goes in clear text: do not log requests.

**Between players**, all on one UDP socket (port 3658, else one of the next 16):

| | |
|---|---|
| data | `ff`, flags and kind, source and destination port (big endian, 2 bytes each), 4 bytes of digest if flag `20`, content |
| stream | `ff`, flags and kind, digest if flag `20`, a TCP segment: the original has its own TCP (`p2p_tcp.cpp`) |
| flags | `80` always, `40` broadcast (one port only), `20` digest |
| kind | 3 to 6 data, 7 to 10 stream: +1 encrypted, +2 signed |
| encrypted | 4 bytes IV (repeated 4 times), AES-128-CFB128 |
| signed | first 4 bytes of HMAC-SHA1 over the encrypted content |
| digest | first 4 bytes of HMAC-SHA1 with the communication id as key and nothing as text |
| signaling | data from and to port 65535. `SHAD`, a kind: 5 ping, 6 pong (17 bytes), 7 handshake (62), 10 control (50); structures in `np_signaling_state.h` |
| to the server | `01`, 16 bytes name, own address (21 bytes); back come address and port as it sees them (6 bytes). Both are signaling too, so they have the 6 bytes of a data packet's head before them |
| through the server | `SMRL`, 2 send or 3 deliver, address, port, then the packet: used when a peer has not answered for 4 s |

## Libraries

| | used by | in Blood |
|---|---|---|
| protobuf, 44 abseil DLLs | client, handler, scores, matching | the `proto` package |
| OpenSSL (libcrypto and zlib stay in the release: ffmpeg's DLLs need them) | http (TLS), p2p_crypto | HMAC-SHA1 is in `std.crypto`. Its AES is only public as AES-GCM, so the AES of a block comes from Windows' BCrypt, which `net/` links; CFB is a loop around it. Random bytes: BCrypt too |
| cpp-httplib, zlib | http | **WinHTTP**, which `win/http.blood` already uses for the launcher: TLS, keep-alive, gzip, Windows' certificates. That also makes `windows_trust.h` needless: it teaches OpenSSL Windows' roots |
| wepoll | host_net | `WSAPoll` over the sockets of one epoll, at most 128, and a loopback pair to wake it |
| miniupnpc | net_upnp | stays a library: see "Not to be ported" |
| Boost, fmt, nlohmann, magic_enum | everywhere | not needed |

Blood's own `tls` speaks TLS 1.3 only and `http` stands on it; what the community server speaks is not known here, and
WinHTTP takes both. `BB_HOST_ROUTES` (connect to another address, keep the name) is an option of its requests
(`WINHTTP_OPTION_RESOLUTION_HOSTNAME`, from Windows 10 21H1).

`std.sys.Net` needs effects that callbacks and game threads do not have; use `net/sock.blood`.

## Testing without internet and account

| what | how |
|---|---|
| packets, codecs, tables, structures | random input, both sides, bytes equal: `net_tests/messages.blood` |
| P2P's TCP | it gets time and segments as arguments. Two connections of either side joined by a list; the same random losses, order and times; the same segments must come out. Then Blood against C++ |
| sockets | the same series of calls on both, against each other and against a plain socket on 127.0.0.1. Errors too: refused, aborted, would block |
| the client | a server that plays a script (`net_tests/loopback.blood`): both must send the same bytes and report the same events. It needs one that also *reads*: piece 10 makes it, the others use it |
| HTTP | a loopback server with fixed answers: lengths, chunks, gzip, redirects, silence. `SHADPS4_HTTP_HOST_OVERRIDES_JSON` with `{"*": "http://127.0.0.1:PORT"}` sends everything there. TLS: only that a wrong certificate is refused |
| rooms, scores | a small shadNet server in `net_tests/`, a few hundred lines: signs anybody in, keeps rooms and scores in memory. It proves that both sides agree, not that the real server would: for that compare the requests' bytes |
| two players | `together`: two processes on 127.0.0.1 with a server for both |
| the router | `BB_UPNP_URL` names its description, so that nobody is searched for by multicast: a web server of the test's answers |
| the game | offline `game.sh` for every piece, that nothing broke. Online never |

## The pieces

**1 to 19 are done; 20 is left.** The tables stay as the record of what came from where; how a piece "meets the C++
that is left" is history.

*Lines* are the whole files; *port* what is reached, less what only "A" functions need. Difficulty: 1 easy, 2 needs care,
3 threads with consequences. No two pieces share a C++ file (but `np_matching2_internal.cpp`, where 16 and 18 cut different
functions and share one glue file), a Blood file or a block of variables.

### Wave 1: needed nobody

| piece | C++ files | lines | port | imports | how it meets the C++ that is left | test | |
|---|---|---|---|---|---|---|---|
| **1 codec** | `p2p_crypto`, `p2p_codec` | 374 | 290 | | `FramingCodec` and `Keyring` stay as empty classes; the keys live in Blood | bytes | 1 |
| **2 stream** | `p2p_tcp` | 878 | 770 | | `TcpConnection` stays a class with a handle; `emit` is a C function | segments | 3 |
| **3 translate** | `net_translate`, `net_log` | 928 | 560 | | 25 plain functions | every input | 1 |
| **4 objects** | `host_net`, `guest_net`, wepoll | 2,660 | 1,820 | | about 45 functions on ids; the class of P2P sockets is asked through the glue until 7 | series of calls | 3 |
| **5 the PC** | `net_util`, `netctl`, `net_ctl_obj`, `net_resolver`, `net_upnp`, `net_kernel` | 2,120 | 700 | 6 | 10 getters for `netctl`; the resolver's ids come from 4 | equal answers on this PC | 1 |
| **8 http** | `http`, `windows_trust.h` | 4,828 | 2,200 | 24, 2 `sceSsl` | 11 functions, called by the web API | loopback server | 2 |
| **10 client** | `client` | 1,141 | 960 | | `ShadNetClient`: about 15 methods and its callbacks, which the glue keeps | script server | 2 |
| **12 manager** | `np_manager`, `np_common`, `np_auth`, `np_utility` | 3,467 | 900 | 33 | asks `NpHandler` about 10 things through the glue | series of calls | 2 |
| **13 scores** | `np_score`, `np_handler_score` | 3,047 | 1,450 | 14 | sends through the client, gets replies from the handler | requests' bytes, replies into equal memory | 2 |
| **14 signaling** | `signaling_handler`, `np_signaling_state`, `_transport` | 2,549 | 1,950 | | its state is a member of `NpHandler`: moves whole, leaves that empty. **Together with 15 if one agent has time** | two engines joined by a list, time given | 3 |

### Wave 2: better after others

| piece | C++ files | lines | port | imports | after | test | |
|---|---|---|---|---|---|---|---|
| **6 net** | `net` | 3,056 | 1,240 | 35 | 3, 4 | series of calls with the game's structures | 2 |
| **7 transport** | `p2p_transport`, `net_p2p`, `net_p2p_ioctl` | 1,399 | 1,070 | | 1, 2 | two on 127.0.0.1, one Blood, one C++, with losses. Adds the setting for the address | 3 |
| **9 web API** | `np_web_api`, `np_web_api_internal`, `np_handler_web_api` | 3,423 | 1,670 | 17 | 8 | loopback server; events pushed in | 2 |
| **15 signaling's functions** | `np_signaling`, `np_signaling_helpers` | 1,242 | 560 | 7 | 14 | series of calls; order of callbacks | 2 |
| **16 rooms: answers** | `np_matching2_internal`: the `Build...` functions | 1,340 | 450 | | | random messages, equal trees (compare by walking) | 2 |
| **17 rooms: requests, events** | `np_matching2_mm` | 1,510 | 900 | | 10, 16 | requests' bytes; the same notifications, the same callbacks | 3 |
| **18 rooms: functions** | `np_matching2`, `_signaling`, contexts and dispatcher of `_internal` | 2,100 | 1,100 | 27 | 14, 17 | series of calls | 2 |

### Wave 3

| piece | C++ files | lines | port | note | |
|---|---|---|---|---|---|
| **11 handler** | `np_handler`, `_friends`, `_trophy` | 1,303 | 850 | the middle of everything | 3 |
| **19 the end** | `bbnet_glue`, settings | 1,400 | 200 | `bbnet` leaves the build, and 47 DLLs the release | 1 |
| **20 the switch** | Blood's launcher: server, name, password, relay, and `host_overrides.json` in `prep/` | new | ~400 | with the original's rules (`old/launcher/bbport_launcher_win.py`, `old/run.py`); after a real test by two people | 2 |

## Not to be ported

The files listed as not reached or never compiled; in the rest every function whose name is not in the game's 165 and that
no reached one calls. Static reach is generous in three places, where the port can leave out more:

- `a_variant` is only set by `sceNpMatching2CreateContextA`, which the game does not import. So all `Build...PayloadA`,
  `MmCreateJoinRoomA`, `MmJoinRoomA` and the "A" halves of the events are dead.
- Neither are `SendRoomMessage`, `RegisterRoomMessageCallback`, `GetRoomDataInternal`, `GetUserInfoList`, `GetRoomDataExternalList`,
  `GetRoomMemberDataExternalList` or `SetUserInfo`: their requests are never sent and their replies never come. A room message
  that arrives is only logged.
- `np_handler_tus`, and title storage in `NpHandler`, wait for replies to requests that nobody can send.

IPv6, Linux and macOS branches go.

**miniupnpc stays a library**; what `net_upnp.cpp` did with it is `net/router.blood`. UPnP cannot go: `BB_UPNP` is off when
nothing sets it, but the original's launcher sets it to 1 (`online_upnp`), and without it a host behind a router is
reached only through the relay or a port opened by hand. A protocol of our own could only be tested with real routers.

## Differences known

- Blood logs a name that is not UTF-8 with replacement signs; the lookup gets the bytes as they are.
- An answer to `sceNpLookupNpId` that comes when the request is aborted, deleted or its context gone is dropped; the
  original writes it to the game's memory all the same.
- The handler: an answer that is faster than the note of its request is not lost, for no kind of request. Friends' states,
  uploading trophies, "appear offline" and title storage are left out, as the game cannot ask for them; what arrives of them
  is only logged. The settings are read as UTF-8, not in Windows' code page. Stopping while it connects takes no time.
- Rooms: a message from another player in a room is not logged with its content (`BuildRoomMessagePayload`); the first
  line of `SetRoomDataInternal` and `SetRoomDataExternal` says `caller=0x0`. An answer to "where is this player" that comes
  after the 5 s is dropped, where the original keeps it for ever. An answer that is faster than the note of its request
  is not lost. No context without parameters or NP ID: an error, where the original crashes. Lists of more than 65,536,
  or without an address, count as empty.
- `probe` answers at once when a server refuses the connection; the original waited out its 3 s.
- HTTP: the type of a body is said once, not twice. WinHTTP resolves `/../` and `/./` in a path, turns `\` into `/` and
  drops tabs; it says `Connection: Keep-Alive` and never `Expect: 100-continue`. A `Content-Length` of the game's gives way
  to the real one. A header that cannot be sent fails at once instead of after 120 s. A server that cuts the TLS handshake
  counts as "could not connect" (2), not as an SSL error (8). Only Windows' certificates count: the built-in ISRG roots and
  `BB_WINDOWS_TRUST` are gone. `BB_HOST_ROUTES` needs Windows 10 21H1.
- Web API: deleting a request that is unknown or in use no longer leaves the library locked for ever. A failed question for
  the status leaves the game's variable alone. An event name of more than 64 letters or with a zero in it is dropped.
  Invitations are logged but not kept: nobody read them. What only firmware 4.00 and later does is left out.
- The client answers at once too: it gives up on a server that refuses after 15 s instead of 47 s. It refuses a greeting of
  more than 8 MiB. A web API event with a length of 2 GB or more crashed the original; here the field is empty.
- Scores: the original puts a request on its list after sending it; an answer that is faster is lost and the game waits
  for ever (seen once in some thousand calls on loopback). Blood adds it first. An answer to a request that the game has
  given up is no longer written to the game's memory; an answer to another question than the one asked is refused, where
  the original wrote to address 0; and `sceNpScoreRecordGameData` refuses more than 256 MiB.
- `transport` keeps at most 8,192 datagrams for a socket (the original only counts bytes, so empty ones had no end), and 4,096
  addresses behind the relay. An address in `BB_P2P_ADDRESS` that is none leaves the players' network off.
- Blood's `proto` refuses a message with a number of more than 64 bits, a field number of more than 29, or a field of the
  wrong kind; protobuf drops the upper bits, or keeps the field as unknown. No encoder writes such.
- The router: `BB_UPNP_URL` is new. Its threads cannot hold up the end of the process.
  A port that was opened is closed when the game calls `exit` or the transport stops. As in the original it stays open
  on the router when the window is closed or the game restarts: both end the process at once. The next start asks for the
  same port again.

## Seen on the way

The original can sleep for ever in a receive from another player that has no time limit: the other side has ended the
stream, a look without waiting finds that, but the sleeper was not woken. 33 of 750 runs of the players' script of
`objects`; the cause is not known. Blood in the same runs: never. The test lets the original look again after 3 s, not Blood.

## Trying it for real

The settings are environment variables. `bb-prep.exe` hands on those it was started with, and so does the launcher, except
that it sets `BB_ONLINE=0`: for a try, build a launcher with `1` there (`launcher/play.blood`), set the others, and start it from
the same console. None of this has been tried. The original's launcher knows the servers (`old/launcher/bbport_launcher_win.py`,
at the top).

| | |
|---|---|
| `BB_ONLINE` | `1`: online. The patches that are cheats and the offline chalice dungeons are off then |
| `BB_SHADNET_SERVER` | `host:port` of the shadNet server; without a port 31313. Both players need the same |
| `BB_SHADNET_WEBAPI` | `http://host:31315`, the same server's web side |
| `BB_SHADNET_NPID`, `BB_SHADNET_PASSWORD` | the account's name and password there. The account has to exist: only the original's launcher can make one. The password crosses the network readable, so take one that is used nowhere else, and do not put it in a file of this repository |
| `BB_SHADNET_TOKEN` | only for a server that wants one |
| `BB_UPNP` | `1`: the router is asked to forward the UDP port. Off when nothing sets it; the original's launcher has it on |
| `BB_UPNP_URL` | the address of the router's description, when it does not answer to the search |
| `BB_P2P_PORT` | another UDP port than 3658, as for a port that was opened by hand |
| `SHADPS4_HTTP_HOST_OVERRIDES_JSON` | another place for the file with the servers, see below |
| `BB_HOST_ROUTES` | `host=address,...`: the web requests to that host go to this address |
| `BB_GPU_LOG` | `info` or `trace`: how much is logged |

**The file with the servers.** The game knows only the address of its own, real server, for messages, bloodstains and its
sign-in. The original's `old/run.py` writes `user\host_overrides.json` before each online start; **`bb-prep.exe` does not do that yet**, and
without it the game asks the real one. **So write it before the first start**: to `user\host_overrides.json` in the data folder, with
the community's server (`COMMUNITY_SERVER` in `old/run.py`) for `COMMUNITY`:

    { "https://ss4.scej-network.jp:20443": "https://COMMUNITY",
      "https://bb-playlog-prod.s3.amazonaws.com:443": "https://COMMUNITY:18671",
      "https://bb-playlog-test.s3.amazonaws.com:443": "https://COMMUNITY:18671" }

**Relays.** There are two. The shadNet server passes packets between players on by itself when they do not reach each other
for 4 s: nothing to set. The original's "Russia route" is another address for the same servers: that address in
`BB_SHADNET_SERVER` and `BB_SHADNET_WEBAPI`, and `BB_HOST_ROUTES=host=address,...` for the names the game's web requests go to
(`relay_routes` in `old/launcher/bbport_launcher_win.py`).

**What to look for in the log**: `Co-op: ... online play on`, `Imports: ... are Blood`, `ServerInfo OK`, `Logged in npid=`,
`Server features: matching2_enabled=true`, `P2P on UDP port`, and with `BB_UPNP=1` `UPNP: mapped UDP port`. With the other player
`Peer connect request from shadNet`; `connecting through the relay` means that the direct way did not work.

## What only two real players can find out

- Whether a real server takes our packets as it takes the original's: they are the same bytes in the tests, but the servers
  in the tests are our own.
- TLS with the community's server, and what the game makes of its answers: messages, bloodstains and summon signs all
  come from there.
- Whether the game's own steps work: ringing the bell, finding, joining, fighting together, going home, an invader. The tests
  call the game's functions in an order of ours.
- Two routers: opening the port with UPnP, finding the way without it, and the server's relay. Here everything has one address.
- Losses and delays of a real line. The streams were tested with made-up ones.
- A long session: a dropped connection that comes back, a PC that sleeps, a server that restarts.
- Blood with the original on the other side: their packets are equal, but a whole session was only between two of ours.
- How smooth it stays: what the threads and callbacks cost while the game draws was never measured.

There is nothing to find out about voice chat: the game's `sceVoice` functions do nothing, as in the original.

## How these numbers were made

Lines reached: the relocations and calls in `bbnet`'s object files (`llvm-objdump`), walked from the 165 functions the game
imports and the `bbnet_...` calls, each function counted with its lines from the debug information. Virtual calls and
callbacks count as reached when their address is taken, so this is an upper bound. Imports: the names in the linked game
image against the `LIB_FUNCTION` lines and Blood's lists; the log line "Imports: ... are Blood" agrees. Nothing here was
measured in an online game.
