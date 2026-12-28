# RPC and in-process transport performance

Where time goes between genie, wish and bison at genie `ee0d6ee` (wish
`5caabdf`, bison `1f5f0eb`), and how to stop serializing RPC calls when client
and server share a process **without a second code path**. No engine code was
changed; `prototypes/` holds working patches.

It is written for the agents that will implement it. Findings have stable IDs.
Section 8 orders the work, section 9 records the design decisions, section 10
says how to repeat every number. Line numbers are left out: search for the
symbol.

Priorities and efforts are those of
[../66_performance_and_cleanup_review/REPORT.md](../66_performance_and_cleanup_review/REPORT.md)
(P0 now to P3 when the file is open anyway; S under a day, M a few days).

## 1. Summary

1. **One code path can be as fast as the old standalone mode.** Split the
   transport, which moves messages, from a **serializer**, which decides what a
   message looks like. Client and server take both; the default is today's bison
   format, so existing code compiles and behaves as before. genie passes a
   `null_serializer`. A 1 MiB call then takes 0.24 ms instead of 4.6 ms; a small
   call 36 us instead of 67 (RPC-1 to RPC-3).
2. **That does not make genie's frames faster.** genie makes 20 RPC round trips
   while it starts and none afterwards. All of its serialization together takes
   0.7 ms per run; RPC code is at most 0.1% of the CPU samples (section 2).
   Do this work for wish applications, for large transfers, to delete
   3,145 lines of duplicated standalone code (CLN-1), and so that genie can use
   RPC freely later.
3. **For small calls the codec is not the main cost.** It is at most 7 of about 60 us.
   Handing the call from thread to thread, and a new thread for each `set()`,
   cost far more. Skipping serialization alone would have disappointed.
4. **A data race in bison was found on the way** (BUG-1, P1): encoding and
   first field lookups write to class prototypes shared between threads.
5. **What does speed genie up** is in the editor: rows of the Hierarchy that are
   scrolled out of view still cost a full widget setup. Skipping them earlier
   halves the editor's UI time with 2,000 or more objects (UI-1).

| ID | Priority | Effort | Repository | What | Patch |
|---|---|---|---|---|---|
| BUG-1 | P1 | S | bison | Data race on class prototypes | 01 |
| RPC-1 | P2 | M | bison | A serializer next to the transport, and one that does nothing | 02 |
| RPC-2 | P2 | S | bison | No thread per `set()`, `clear()`, `instantiate()` | 02 |
| RPC-3 | P2 | S | bison | Responses and events skip the client's receive thread | 02 |
| UI-1 | P2 | S | wish | Skip hidden tree rows before their setup | 04 |
| APP-1 | P2 | S | wish, genie | genie uses the null serializer | 05, 06 |
| CLN-1 | P2 | M | bison, wish | Rebuild `standalone` on client + server | none |
| SRV-1 | P3 | S | bison | Idle dispatch workers sleep | 03 |
| BUG-2 | P3 | S | bison | Data race in the named-pipe client's `shutdown()` | none |
| RPC-4 | P3 | M | wish | No thread per wish client helper | none |

## 2. What genie does today

`app/main.cpp` creates a `memory_server_transport`, a `genie::server` and an
`app::app_client` in one process. The scene, scripts, editor panels and MCP
tools run inside the server and call C++ directly; none of them uses an RMI
proxy.

Measured with a counter in `envelope::encode()`/`decode()`, runs of 10 to 15 s:

| Run | Requests | Responses | Events | Codec time, whole run | Bytes |
|---|---|---|---|---|---|
| game, `hub` | 20 | 20 | 1 | 0.68 ms | 4,072 |
| editor, 500 objects | 20 | 20 | 6 | 0.70 ms | 4,628 |
| editor, selection changing 10 times a second | 20 (+1 at exit) | 20 | 6 | same | same |
| editor, game playing | 20 | 20 | 6 | same | same |

All 40 request and response messages are sent within 0.45 s of the first one:
connect, 12 `instantiate`, 6 `call`, 1 `set`. A loading screen
(config `loading.scene`) adds one `status` call per 16 ms until the scene is loaded.
After that only widget events with an RMI id reach the client, which has no
handler for them.

Share of CPU samples while the editor runs (`perf`, cpu-clock, all threads):

| Case | rmi | bison `dynamic` | malloc | wish | imgui | genie |
|---|---|---|---|---|---|---|
| `hub`, playing | 0.0% | 8% | 9% | 8% | 10% | 16% |
| `ed_500`, selecting | 0.1% | 10% | 11% | 19% | 17% | 6% |
| `st_4k_4atlas`, playing | 0.1% | 9% | 19% | 16% | 8% | 30% |

The rest is drivers, kernel and libraries.

Two consequences:

- A blocking RPC in genie waits for the session's lock, which the render thread
  holds for the whole tick and draw. If genie starts to use RPC at run time,
  that wait (up to a frame) dwarfs everything in this report. The fix is CPU-9
  of [spec/66](../66_performance_and_cleanup_review/REPORT.md). It waited for
  REN-3, which is done.
- Frames are short: 0.5 to 0.7 ms of CPU work in the demo scenes, 1.8 ms with
  4,000 visible sprites, so there is little left to find outside the editor.

## 3. What one RPC costs

Round trip over `memory_transport`, median, 4-core Linux container, g++ 13
`-O2`, nothing else running. "Default" and "null" are the serializers with patches 01 to 03. "Standalone" is
today's `bison::rmi::standalone`, which does not serialize. Medians of five
runs, before and after alternating.

| Case | Today | Default | Null | Standalone |
|---|---|---|---|---|
| Call, 2 small arguments | 67 us | 70 | **36** | 31 |
| `set()`, 2 fields | 85 us | 69 | **32** | 50 |
| `get()`, all fields | 62 us | 68 | **32** | 29 |
| `instantiate()` + `destroy()` | 155 us | 136 | **67** | 81 |
| Call, 200-node tree | 1,020 us | 1,100 | **490** | 460 |
| Call, 1 MiB of bytes | 4,580 us | 4,220 | **240** | 210 |
| 1,000 one-way calls, each | 6.5 us | 8.2 | 12.5 (see below) | 33 |

The default serializer keeps today's cost: `set()` and `instantiate()` gain from
RPC-2, small calls and bursts lose up to 10% and 1.7 us.

"200-node tree" includes about 190 us in which the benchmark builds and frees the
tree.

Most of a small call is waiting for sleeping cores to wake up, so it depends on
what else runs. With other processes keeping the cores awake, a small call took
19 us before and 6.5 with patches, `set()` 31 and 5.4.

Where the time of a small call goes today:

| Part | Cost |
|---|---|
| Encode and decode, request and response | about 4 to 7 us |
| Caller to dispatch worker, worker to client thread, client thread to caller | about 50 us |
| Extra for `set()` and `instantiate()`: a `std::async` thread | about 10 to 15 us (33 to 38 on its own) |

The codec is what counts for large payloads: 1.7 ms per MiB for one encode and
decode, because the payload is copied into its own buffer and then again into
the envelope (`envelope::encode()`), and the client copies the decoded payload
once more (`process_frame()` calls `env.payload.clone()`).

**One-way bursts are slower with the null serializer on glibc**, 12.5 instead of
6.5 us per call. The message is allocated on one thread and freed on another,
and glibc's malloc makes both threads wait for the same arena. With jemalloc
preloaded the same burst goes from 4.4 to 3.2 us. genie sends no such bursts;
see the risks of RPC-1.

## 4. Why the earlier standalone mode became complicated

It replaced the *whole path*, not the serialization. `rmi::standalone` has its
own copy of every server handler, `wish::standalone` its own copy of the render
loop and of about 50 client helpers, and the applications, C ABI and tests have
a branch for each mode. The copies have drifted apart. For example
`wish::standalone::render_loop()` has no `set_max_fps()`, no external render
loop and no extra frames after raw input, copies the event handlers every frame,
and copies `emit_event` out of the locked session, which the comment in
`wish::server::render_iteration()` warns against. `standalone::handle_set()`
always copies its payload; the server's does not.

The approach here is different: **client and server stay as they are and are
given two independent parts.**

| Part | Question it answers | Implementations |
|---|---|---|
| Transport | How does a message get to the other side? | memory, socket, TLS, named pipe, stream, terminal: all unchanged for their users |
| Serializer | What does a message look like on the way? | `bison_serializer` (default), `null_serializer`, or one written by the user |

```
client:  envelope -> serializer.pack() -> message -> transport.send_message()
                                                          |
server:  envelope <- serializer.unpack() <- message <- transport.receive_message()
                     (only if it is bytes)
```

A `message` is either bytes or an envelope. `null_serializer` returns the
envelope itself. There is no mode flag and no `if (standalone)` anywhere: the
application chooses two objects when it creates its client and server.

```cpp
rmi::server srv{transport};                                  // as today
rmi::server srv{transport, std::make_shared<null_serializer>()};  // genie
rmi::client c{socket_client_transport{host, port}, std::make_shared<my_format>()};
```

## 5. Findings: bison RPC

### BUG-1 Data race on class prototypes

**Priority:** P1 **Effort:** S **Patch:** `01_bison_registry_race.patch`

**Code:** `src/bison/bison_object.hpp`: every walk up the class hierarchy
(`dynamic::findField()`, the method lookup, `findClass()`, `addClass()`,
`serializeWithSchema()`, `deserializeWithSchema()`).

**Evidence:** these functions walk the class hierarchy with
`prototype->as<key_t>(PARENT)` while holding the registry's **read** lock.
`as()` calls `remember_field()`, which writes the prototype's `field_index`, a
`std::vector` that is resized on first use. Two threads doing this at once
corrupt the heap in the worst case. ThreadSanitizer reports 187 races in
unmodified bison's `rmi_test`, 186 of them this one (test
`RmiDispatchPool.ManyConcurrentSessionsAllSucceed`). With the patches only BUG-2
is left, reported twice. genie looks up fields on the render, client,
loader and worker threads, so it is exposed. No crash was observed.

**Change:** a private `parent_key()` that reads `fields_` directly, used in all
seven places. **Do not** call `as()`, `operator[]` or `findField()` on a
registry prototype under a read lock.

**Tests:** the existing suite under `-DBISON_SANITIZE=thread`. bison has no CI job
that runs tests today; this one would pay off.

### RPC-1 A serializer next to the transport

**Priority:** P2 **Effort:** M **Patch:** `02_bison_serializer.patch`

**Change:** six parts, all in bison.

**a) The interface**, in the new `src/rmi/shared/serializer.hpp`:

```cpp
using message = std::variant<envelope, bison::buffer>;

struct serializer_iface {
  virtual message pack(envelope env) const = 0;             // sending thread
  virtual envelope unpack(const bison::buffer& bytes) const = 0;  // throws if malformed
  virtual bool in_process_only() const { return false; }
};
using serializer_ptr = std::shared_ptr<const serializer_iface>;
```

`bison_serializer` calls `envelope::encode()`/`decode()`; the wire format
(`FORMAT.md`) is the same. `null_serializer` calls `env.detach()` (part c) and
returns the envelope. An instance is shared by all sessions and threads, so it
must be stateless or thread-safe. `to_envelope(serializer, message)` unpacks
bytes and passes envelopes through.

Every constructor of `client`, `server` and `bridge` gets a last parameter
`serializer_ptr serializer = default_serializer()`; the bridge has one for each
side. It is a constructor argument, not a setter, so it cannot change while
messages are on their way. Client and server must use the same format; nothing
negotiates it.

**b) Transports stay free of formats.** `client_transport_iface` and
`server_connection_iface` get `send_message()` and `receive_message()`, whose
defaults call `send()`/`receive()` with the bytes. No existing transport, nor one
written by a user, has to change. Only the memory transport overrides them and
returns `true` from `carries_envelopes()`. Details:

- `connect()` and `listen()` throw `std::invalid_argument` when the serializer
  is `in_process_only()` and the transport does not carry envelopes.
- `client::connect()` fails the waiting request when the first answer cannot be
  decoded. Otherwise two different formats would make it wait forever, as an
  undecodable answer was simply ignored.
- On the memory transport `null_serializer` and `bison_serializer` understand
  each other, because the receiver only unpacks bytes.
- `send_response()` must trace the payload *before* packing it: it is moved.
- `bridge_upstream_transport` unpacks in order to pick out events, and passes on
  the envelope, so messages are no longer decoded twice.

**c) `dynamic::detach_payload()`**, new public function in `bison_object.hpp`. It turns
an object into exactly what `deserialize(serialize())` would return, without
producing bytes. This is what makes skipping the codec *safe*, and what a plain
move or a shared pointer would get wrong:

- Methods, userdata, the factory and field attributes are dropped: they never
  cross the wire.
- Every nested object becomes a new instance of its registered class, made by
  `create_instance()`. wish relies on it: a received template consists of typed
  `ui_element`s.
- Sender and receiver share nothing afterwards. A nested object that only the
  message owns (`use_count() == 1`) is moved from; one that somebody else holds
  is copied. A plain classless node that only the message owns is kept as it is.

`envelope::detach()` applies it to `payload` and `error`.

Do not call it plain `detach()`: classes derived from `dynamic` inherit the
name, and it would hide genie's free function `detach(object&)` in
`save_manager`.

**d) `pack()` runs on the sending thread, under the locks the sender holds**,
where encoding runs today: a response may hold pointers into session objects.
The queues of the memory transport hold `message`s.

**e) Ownership instead of copies.** `client::process_frame()` takes the envelope
by value and moves the payload into the result. `server::handle_call()` frees
its arguments before it sends the response; without this, the caller and the
worker fight for the same malloc arena and a 200-node call takes 1,250 us
instead of 500.

**Risks:**

- `use_count() == 1` is only a safe test if nobody holds a `weak_ptr` or raw
  pointer to a nested object of a message it is sending and uses it at the same
  time. The `weak_ptr<dynamic>`s in genie (scripts, animation, previews) point to
  scene objects and widgets, which the session owns as well, so they are copied.
  State the rule in the comment of `detach_payload()`.
- Code that kept using a payload after handing it over by `std::move` now sees
  an empty object more often. The API already takes payloads by value.
- One-way bursts on glibc (section 3). If a wish application is affected, link
  the application with a thread-caching allocator; do not add a special case to
  the transport. The default serializer is hardly affected. Not measured on
  Windows.
- Errors in serialization itself (an unsupported type) do not show up in a
  program that uses the null serializer. The equality test below covers the
  field types.

**f) Tests**, in the patch:

- `RmiE2E` and `BridgeTest` (39 tests) are parameterized and run with both
  serializers.
- `Serializer.*`: a custom format over an existing transport, the
  `invalid_argument` errors, null and bison mixed in one process, and two
  different formats fail instead of hanging.
- `DynamicDetach.*`: `EqualsASerializationRoundTrip` (every field type, nested
  and shared objects, a class with a factory, compared byte by byte),
  `SharesNothingWithTheSender`, `MovesWhatOnlyTheMessageOwns`,
  `DropsMethodsUserdataAndAttributes`. The first one found a real mistake in the
  prototype. Whenever a field type is added to bison, extend it.

### RPC-2 No thread per `set()`, `clear()` and `instantiate()`

**Priority:** P2 **Effort:** S **Patch:** `02_bison_serializer.patch`

**Evidence:** `proxy::dynamic::set()`, `clear()` and `client::instantiate()` map
the response with `std::async(std::launch::async, ...)`, that is, a new thread
that waits. Starting and joining one costs 33 to 38 us.

**Change:** a new struct in `proxy.hpp` and an overload of `send_request()` in
`proxy_backend`:

```cpp
struct completion {
  std::function<void(bison::dynamic)> done;
  std::function<void(std::exception_ptr)> failed;
};
virtual void send_request(key_t op, key_t object_id, dynamic payload, completion done) = 0;
```

`client::pending_` stores a `completion` per request instead of a promise;
`resolve_with(promise, map)` makes one from a promise and a conversion.

**Risks:** completions run on the thread that receives the response, so they
**must not block and must not issue an RPC**. `client::on_instantiate()` now
runs there. Nothing in the three repositories overrides it, but it is a public
hook: document the change.

A `std::async` future blocks in its destructor, a promise's future does not. So
`proxy->set(...);` with an ignored result waits for the server today, by
accident, and will not any more. The order of requests stays the same. Known
places: the wish modules `mpv`, `nano`, `pix` and `tail` (in `client/`) and the
wish examples `calculator` and `demo`. None of them needs the wait as far as
the code shows; check them when updating, and search for others.

The patch gives `rmi::standalone` a stub of the new overload that starts a
thread. Replace it, or let CLN-1 remove the class.

### RPC-3 Responses and events skip the client's receive thread

**Priority:** P2 **Effort:** S **Patch:** `02_bison_serializer.patch`

**Evidence:** each thread hand-off costs about 15 to 20 us. A response passes
two: dispatch worker to client thread, client thread to caller.

**Change:** `client_transport_iface::deliver_to(sink)`, which does nothing by
default. The memory transport stores the sink, and the server's `send_message()`
calls it directly for an envelope. `client::connect()` passes `process_frame()`
when its serializer is `in_process_only()`. **Bytes are still queued**: unpacking
them is not work for the sender, which may hold the session lock. The receive
thread stays: byte transports need it, and it notices disconnects.

**Risks:**

- `process_frame()` now runs on the server's thread, often under the session
  lock. It may only resolve promises and put events into the client's event
  queue, which is all it does. User event handlers still run on the client's
  event thread.
- `shutdown()` removes the sink under its write lock and so waits for a delivery
  in progress. Calling `disconnect()` from a completion would deadlock; the rule
  in RPC-2 forbids it. Keep the order in `disconnect()`: transport first, then
  threads, then `fail_all_pending()`.

### SRV-1 Idle dispatch workers sleep

**Priority:** P3 **Effort:** S **Patch:** `03_bison_idle_workers.patch`

**Evidence:** `rmi::server` starts one dispatch worker per hardware thread and
assigns sessions to them in turn. Workers without a session wake up every 5 ms
to look, and the one with genie's only session polls as often. In this 4-core
container that is 4 threads with 195 wake-ups and 2.6 to 3.8 ms of CPU time per
second each, about 1.2% of one core. It grows with the number of hardware
threads.

**Change:** a worker without sessions waits on its `synchronized` session list
until `start_session()` or `join_workers()` notifies it. A worker with one
session polls every 50 ms instead of 5: `receive` returns at once when a message
arrives, so nothing waits for this. After the patch
three threads never wake up and the fourth does 20 times per second (0.6 ms).

**Risks:** the second session of a worker can wait up to 50 ms for its first
turn, and `stop()` takes up to 50 ms. `join_workers()` must take each list's
lock once before notifying, or a worker can miss the shutdown.

### BUG-2 Data race in the named-pipe client's `shutdown()`

**Priority:** P3 **Effort:** S

ThreadSanitizer: `named_pipe_client_transport::shutdown()` writes a flag that
`is_connected()` reads on the receive thread (test
`NamedPipeTransport.ClientReconnectsAfterTheServerGoesAway`). Both hold only a
read lock. Make the flag a `std::atomic<bool>`. genie does not use this
transport.

## 6. Findings: wish

### APP-1 genie uses the null serializer

**Priority:** P2 **Effort:** S **Patches:** `05_wish_server_serializer.patch`,
`06_genie_null_serializer.patch` **Needs:** RPC-1

`wish::server` has its own constructor, so it needs the extra parameter (with the
same default) and passes it on. `wish::client` and `genie::client` inherit theirs.
genie's `app_client` takes the serializer, and `app/main.cpp` hands one
`null_serializer` to the server and to the client, in the desktop and in the
browser build.

Other places where client and server share a process and could do the same:
`make_upstream_transport()` in `wish/app/wish_cli/desktop/wish_desktop_app.cpp`
(`--with_server`; needs a way to give `bridge_app` the upstream serializer) and
CLN-1. Keep tests on the default unless they test the null serializer.

### CLN-1 Rebuild `standalone` on client + server

**Priority:** P2 **Effort:** M **Needs:** RPC-1 to RPC-3

With the null serializer the separate mode has no reason to exist: small calls
take 36 us against 31, `set()` is faster, the rest is close (section 3). Keep the
class names and the C ABI, replace what is behind them:

| Today | Lines | Becomes |
|---|---|---|
| `bison/src/rmi/standalone/` | 1,266 | A small class that owns a `memory_server_transport`, a `server` and a `client`, both with the null serializer, and forwards |
| `bison/src/app/standalone/` | 223 | Unchanged, or the same treatment |
| `wish/src/standalone/` | 1,099 | Owns a `wish::server` and a `wish::client` |
| `wish/app/wish_cli/standalone/` | 557 | `wish_client_app` and the server's options in one process |

Do bison first, on its own. `rmi_standalone_create()` in `include/rmi_c.h` and
the Python, C#, Rust, Go, Java and C++ bindings built on it must not change.

Behavior to settle or keep:

- **Hooks.** `rmi::standalone` has virtual functions (`on_session_created`,
  `on_session_destroyed`, `on_create_object`, `on_before_dispatch`,
  `on_after_dispatch`). `rmi::server` has the same ones. The inner server is a
  private subclass that forwards them, so subclasses keep compiling.
- **`session_context()`** returns the context: take it from the inner server's
  `session_contexts()` when the session is created.
- **Event handlers** run on the render thread in `wish::standalone` today; they
  will run on the client's event thread. That removes the documented rule not to
  block in them, but code that relied on it for synchronization needs a look.
- **Calls without a transport frame** (`describe`, `get_dictionary`, `get_help`)
  answer from the server's handlers, which differ slightly for namespaces.
- **Automation** (`get_automation_tree()` and so on) exists only on
  `wish::standalone`. Move it to `wish::client`; the service behind it is the
  same RMI object.
- **`set_allow_absolute_paths(true)`** stays reserved for in-process use.

**Tests:** `standalone_app_test`, `rmi_c_test`, `rmi_profiler_test` and the
binding tests in bison; `test_standalone`, `test_user_store`, `test_zip`,
`test_mc`, `test_nymph_cli`, `test_automation_query` in wish. They must pass
without changes other than those listed above. Take a screenshot of
`wish standalone` before and after.

### RPC-4 No thread per wish client helper

**Priority:** P3 **Effort:** M **Needs:** RPC-2

`wish/src/client/client.cpp` has 34 uses of `std::async(std::launch::async)`,
`media_player.hpp` 3 and `wish_app_host.hpp` 2. Those that only convert one
response (`set_style()`, `get_style()`, `list_themes()`, `user_store_*()`,
`notify()`, `log*()`) can use a `completion`. **Leave** those that send several
requests one after the other (`upload_file()`, `download_file()`,
`sync_resource_package()`): they must not run on the receiving thread. For
genie this changes nothing measurable.

### UI-1 Skip hidden tree rows before their setup

**Priority:** P2 **Effort:** S **Patch:** `04_wish_tree_rows.patch`

**Code:** `extern/wish/src/imgui/imgui_ui_renderer.cpp`: `render_vertical_layout()`,
`render_tree_node()`; `imgui_renderer::render_node()`.

**Evidence:** UI-3 of [spec/68](../68_editor_ui_performance/REPORT.md) lets
`render_tree_node()` skip a row that is out of view. By then `render_node()`
has already resolved its font, pushed its id (ImGui hashes the whole path: 8% of
the samples), opened a group and closed it again. With 4,000 objects the
Hierarchy still took about half of the editor's frame.

**Change:** `skip_tree_row()`, called for each child before `render_node()` in
`render_vertical_layout()` and in the sub-tree loop of `render_tree_node()`. It
handles rows that are leaves or closed; all others go the old way.

| Editor, playing | UI before | after | Whole frame before | after |
|---|---|---|---|---|
| `st_4k_4atlas` | 3.0 ms | 1.4 | 6.1 | 4.0 |
| `ed_2000` | 1.7 ms | 0.9 | 2.0 | 1.1 |
| `ed_500` | 0.8 ms | 0.65 | 0.95 | 0.8 |

Screenshots of `ed_500` and `st_4k_4atlas` are identical with and without it.

**Risks:**

- The reserved height must be the row plus one item spacing: `render_node()`
  ends each group with an empty item. The first version left this out and the
  scroll bar became longer.
- Automation: rows skipped this way get no rectangle in the hit-test map. The
  measurements include that map, about 8% of the frame, because the MCP server's
  measuring build had automation on. The gain in a release build is smaller by
  that share. Tests that ask for the rectangle of a scrolled-out row must scroll
  to it first.

**Tests:** in wish `test_imgui_renderer` / `test_imgui_clip`: the content height
of a layout with 100 closed tree rows, most of them out of view, equals the
height with all rows drawn; `select` with scroll-into-view still reaches a
skipped row; an open sub-tree under a hidden row is still drawn.

**Further:** this is still work per object. Emitting only the visible range,
with one spacer above and below, would make it constant. That needs known row
heights and is not worth it below about 10,000 objects.

## 7. Tried or considered, not proposed

| Idea | Why not |
|---|---|
| Run the server's handler on the caller's thread | Saves the last hand-off (about 15 us), but the caller would take the session lock itself. An event handler or a script that calls while the render thread holds it deadlocks or waits a frame, and per-session order is lost. |
| Pass payloads as `shared_ptr` without `detach_payload()` | Client and server would read and write the same objects without a common lock. Nested objects would keep the sender's type and methods, so in-process and remote runs would behave differently. |
| A cheaper codec (one buffer instead of two, no schema for the envelope) | Helps remote connections only and changes `FORMAT.md`. The envelope is about 1.7 us per direction. Worth a look if remote wish sessions become slow. |
| Let the transport serialize (the first version of this report) | The memory transport would always skip the codec, a socket could never use another format, and tests could not choose. The separate serializer costs the same. |
| Agree on the serializer while connecting | The connect request itself has to be read first. Both ends of a connection are configured by the same people. |
| Compile-time or run-time "standalone" switch | What was tried before. Two paths again. |
| Drop events nobody handles on the server | genie sends a handful; the server would need to know the client's handlers. |
| Keep the cell list of `scene_walk` between frames | Prototype; no measurable change in game mode. |
| Link genie with jemalloc | 0 to 20% less frame time depending on the scene (1.93 to 1.69 ms with 4,000 sprites, none in `hub`). One run each, Linux only. A new dependency for a gain that Windows may not show. |

## 8. Work packages

| WP | Content | Repository | Done when |
|---|---|---|---|
| 1 | BUG-1, BUG-2 | bison | `rmi_test` reports no race under ThreadSanitizer |
| 2 | RPC-1, RPC-2, RPC-3 | bison | All tests pass; the table in section 3 is reproduced; ThreadSanitizer is clean for `rmi_test` and `bridge_test` |
| 3 | SRV-1 | bison | Idle genie: at most about 20 wake-ups per second per dispatch worker |
| 4 | Update the submodules in wish, then genie; APP-1 | wish, genie | All tests of both pass; screenshots identical |
| 5 | UI-1 | wish | Table in UI-1 reproduced, screenshots identical |
| 6 | CLN-1, then RPC-4 | bison, wish | Duplicated code is gone, listed tests pass |

WP5 does not depend on the others. If only frame time in genie matters, do WP1
and WP5 and stop.

**Rules for bison:** changes need the owner's approval before they are made
(`CLAUDE.md`, "The bison library"). Commit in a bison checkout, push, then move
the submodule pointer in wish, then in genie; never commit inside
`extern/`. Pushing to bison's `main` moves the base for wish: update wish in the
same session.

**Applying the patches:** `git apply` in order 01, 02, 03 on bison `1f5f0eb`;
04 and 05 on wish `5caabdf`; 06 on genie. They are prototypes: they compile without new warnings and pass
the tests, but the `rmi::standalone` stub of RPC-2 must not be merged and 03 has
no test of its own.

**Documents to update:**

- bison `src/rmi/DESIGN.md`: 5.2 (transport contracts: messages,
  `carries_envelopes()`, `deliver_to()`), 5.5 (in-memory), 6.5 (serializers),
  9.1 and 9.2 (completions, sink, worker waiting). `src/bison/DESIGN.md`:
  `detach_payload()`.
- bison `CHANGELOG.md`: Added serializers for client, server and bridge,
  `null_serializer`, `dynamic::detach_payload()`; Changed: `on_instantiate()` runs on the receiving thread; Fixed BUG-1, BUG-2.
- `FORMAT.md`: say that it describes the default serializer. `docs/performance.md`: new RPC numbers.
- wish `CHANGELOG.md` for APP-1, WP5 and WP6.
- This report: tag findings `[DONE]`, and change the row in `spec/INDEX.md`.

## 9. Decisions

| | Decision | Reason |
|---|---|---|
| D1 | The application gives client and server a transport and a serializer; the default is the bison format (owner's suggestion) | One path for all modes, no flag; any format over any transport; old code compiles |
| D2 | `detach_payload()` is defined by "equals a round trip" and tested for it | In-process and remote runs stay interchangeable |
| D3 | `detach_payload()` runs on the sending thread | Same place and same locks as encoding today |
| D4 | Transports move `message`s; the byte functions stay and the new ones have defaults | No change for the other transports and for user-written ones |
| D5 | Server code keeps running on its dispatch worker | Lock order, order per session |
| D6 | `standalone` stays as a name and in the C ABI | Bindings and examples depend on it |

Open, for the owner: whether bison may be changed as described (WP1 to WP3), and
whether `wish::standalone` may deliver events on another thread (CLN-1).

## 10. Reproducing the numbers

RPC benchmark, needs bison only:

```sh
R=<genie>/spec/69_rpc_performance
git -C bison apply $R/prototypes/0[123]*.patch    # leave out for "today"
cmake -S bison -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build --target bison
sh $R/tools/build_bench.sh bison build rpc_bench && ./rpc_bench
```

Tests and races: `ctest` in that build; `cmake -DBISON_SANITIZE=thread`, then
`tests/rmi_test` and `tests/bridge_test`.

genie, in a copy of `projects/demo` (see sections 13 of spec/66 and 9 of
spec/68 for the scenes and the build):

```sh
git -C extern/wish/extern/bison apply $R/tools/count_rpcs.patch   # on unpatched bison
RPCSTAT=1 build/app/genie ... 2>rpc.txt            # one line per encode/decode
python3 $R/tools/idle_threads.py build/app/genie <demo copy>
GALLIUM_NOOP=true python3 spec/68_editor_ui_performance/tools/measure_editor.py \
    --binary build/app/genie --project <demo copy> st_4k_4atlas:play ed_2000:play
```

**Setup:** Linux container with 4 cores and no GPU; `sdl3_gl` on Mesa with
`GALLIUM_NOOP=true`; RelWithDebInfo, automation on, 1920x1080 for the editor.

**Checked with the patches:**

- bison: all 722 tests pass, 39 of them in both modes. ThreadSanitizer:
  `rmi_test` two warnings, both BUG-2; `bridge_test` none.
- wish, no change needed besides 05: 14 test programs with 497 tests pass, among
  them `test_client`, `test_server`, `test_standalone`, `test_integration`,
  `test_file_service`, `test_imgui_renderer`, `test_mc`, `test_zip`.
- genie: all 3,509 tests were run. One fails, without any connection to this
  work: `SceneGrid.SnapsToTheNearestCellCentreOrCorner` expects the wrong corner
  (its program does not even link bison). `AssetPreviewTest.PlayingItMoves/sdl3_gpu`
  failed once while two test runs shared the CPU and passed three times alone.
  4 tests skip themselves here.
- The same wish and genie tests with `default_serializer()` temporarily
  returning the null serializer: the same results, except for 5 wish tests that
  use sockets or TLS and get the intended `invalid_argument`.
- genie with patch 06 sends 43 messages in a run of the `hub` scene and 48 in the
  editor, none of them as bytes. Screenshots of `tilemap` and `st_500_labels`
  match those of the unpatched build; both builds vary a little from run to run.
  Frame times in game mode are unchanged.

**Not checked:** Windows and MSVC, the browser build (it uses the same memory
transport with few threads, so test it in WP4), a real GPU, the rest of wish's
tests, and the language bindings.
