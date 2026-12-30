# Services

The standard defines seven services a host provides, each an id and a C struct of function pointers that every language
translates. A provider fills the struct and serves it as its service object; a consumer calls through it. The standard
ships the ids, the structs, the descriptions of the four definitions a scope nests, and no provider (see
[replacing.md](replacing.md)); a library serving a service describes it itself (see [descriptions.md](descriptions.md)).
The structs are in `include/weivel/services.h`, `scope.h`, `host.h`, `events.h` and `value.h`, the event bus in
`event_bus.h`, the ids' accessor functions in `src/services.c`, and the conventions every one follows are
[conventions.md](conventions.md)'s.

A plugin gets a service object by listing its id under `services.consumes` in its manifest (see
[manifests.md](manifests.md)), and the core refuses a service the plugin does not consume; resolving the id to the
provider's object is the core's job and the language layer's, never the standard's.

No value crossing these definitions is JSON: JSON is a file format of the standard's defaults, and a service reached
from any language hands its data over as typed structs and the value tree below. An id is also a function, for a binding
that cannot read a macro.

## Config, secrets, paths and log

- **`weivel.config`** answers settings. `all` merges the provider's defaults with what the host stores, a stored value
  winning, and `get` answers one setting as text, a number or a boolean. `get_tree` answers any setting whole as a value
  tree, so a setting that is a list or a record is read as the host stores it. `set` stores a value, replacing any, and
  `settings_file` names the file `set` writes, the one a user edits by hand, so a consumer can tell a user which file
  to change. A value of kind none, or a number that is not finite, is never a value to store. Every operation but a
  release is marked blocking (see [descriptions.md](descriptions.md)), since a provider reads and rewrites its
  settings files under a lock.
- **`weivel.secrets`** keeps secrets as bytes, any bytes at all, under a name. `get` answers the bytes under a name,
  released with `release_secret`, `set` stores them, replacing any, and `remove` deletes them; removing a name that
  holds nothing succeeds. A provider should overwrite a secret's bytes before freeing them. The operation is `remove`,
  not `delete`, so the header stays includable from C++. Every operation but a release is marked blocking, since an OS
  credential store may prompt the user.
- **`weivel.paths`** answers absolute directories the provider owns and keeps the same for the definition's life, so
  nothing is released: where rebuildable files are kept, where settings are kept, and the directory offered as a
  plugin's own. Whether a directory exists yet is not promised.
- **`weivel.log`** takes entries at a level (least important first, append-only). Where an entry goes, how it is
  formatted and which levels are kept are the provider's. `write` is not blocking: a provider buffers an entry or
  hands it off rather than wait on I/O.

## Scope: each plugin sees its own

None of the four above names a plugin, and one definition cannot tell its callers apart, because every plugin that
resolves a service holds the same object. A host that wants each plugin to see its own settings, secrets, directories
or log does it outside those definitions: **`weivel.scope`** (`scope.h`) opens, for one plugin chosen once by its
manifest path, a scope holding that plugin's own config, secrets, paths and log, each NULL where the provider offers
that plugin none. The plugin is chosen when the scope is opened and never again in a call, so the rule that no
operation names a plugin still holds.

A scope may also answer that plugin further services of the provider's own, beyond the four: `services` lists each as an
id the provider names, a definition made for that plugin alone, and the description of that definition. The standard
knows nothing of what such a service does; it only lets a provider hand one plugin a definition no other plugin holds,
which is the one way a definition can refuse what that plugin alone may not do. The description is required, since it is
what lets a host program in any language bind a definition a provider in another made, with no code for that service; it
is checked by `weivel_standard_description_check` alone, since no function answers a definition made for one plugin. The list is appended past the scope's first shape: a provider writes it only within
the `size` the consumer handed in, and a program built against the standard's version 2 or later reads it, the oldest
version the standard supports. The list, its ids and its descriptions live until the scope is released, and a further
service is held to the Threads rule of `services.h` as every definition is.

## Host: what a program runs

**`weivel.host`** (`host.h`) is how a program asks its provider what to run and tells it what happened. The program
decides nothing of its own: the provider's `start` answers a plan, which libraries to load, which plugins to activate
in which order, and whether to serve or to run one action. Time reaches C only through `tick`'s `now`, which keeps the
core's rule that it reads no clock. `tick` is marked blocking (see [descriptions.md](descriptions.md)), since a provider
may wait on I/O in it, as when it checks for updates.

The plan is followed in a fixed order: the program loads the libraries in order, then activates the plugins in order,
opening every plugin's scope before the first activation. It reads and checks a plugin's manifest before opening its
scope, so a plugin whose manifest cannot be read gets no scope and is told as refused. The scope is asked of whichever
library the program loaded serves a described `weivel.scope`, the library it was started with included; when two do,
the first loaded wins, the library it was started with first, and a program none of them serves opens none and offers
the plugin nothing. The program offers each definition the scope answers to that plugin alone, under the standard's id
for it, so the plugin resolves `weivel.config` and the rest by the same ids whether or not a scope stands behind them,
and each further service under its own id, once its description passed the check. It refuses the plugin, withdrawing
every offer already made, when a further service's id is NULL, empty, one of the standard's own seven, given twice,
declared for plugins by a loaded library or provided by the manifest of another plugin of the plan; when its
definition is NULL; when it has no description, or the check refuses its description; and when `services` is NULL
beside a `service_count` above zero. A plugin that registers an id its manifest does not list, and that a scope offers
another, fails its own activation. A program never offers a plugin `weivel.host` or `weivel.scope`, since a scope is
made for one plugin and handed to no other, and a library serving `weivel.scope` offers config, secrets, paths and log
through the scope alone.

An action run calls either an action the plugin's entry offers, by name, or a method of a service the plugin itself
provides, as the plan names it (`action_service` and `action_method`, both set or both unset; one without the other ends
the run). In serve mode the program calls `tick` at once and again at the time the provider answered or once it told a
join's state ([below](#calls-between-programs)), until a stop request. Once `start` has answered ok the program calls `stop` last, once, whatever happened, and exits with the code
`stop` answered (0 to 255), or 1 when `stop` does not answer ok. A stop request takes effect once the call it arrived
during has returned, never in the middle of one. Every plugin the plan named is attempted before a stop that arrived
during activation takes effect, and each is told as activated, refused or failed with the reason. A program whose
process is its own may end it a bounded time after the stop request, during an activation or an action too, and the
calls still to come are then never made.

## Events: what one plugin tells others

**`weivel.events`** (`events.h`) carries an event from one plugin to whoever listens, without either knowing the other.
`publish` sends a payload, one value tree, on a topic; `subscribe` hands in a listener, a definition the plugin makes in
its own language, and answers a subscription the plugin releases. A plugin publishes only on the topics its manifest
lists in `events.publishes` and subscribes only to those in `events.subscribes`, and is refused, the refusal naming the
topic, otherwise: the manifest is the grant, which a user sees at install, so nothing else approves it. A topic has the
capability id's grammar, and one under `weivel` is refused in a manifest (see [manifests.md](manifests.md)), kept for
the host's own topics, of which there are none yet.

Each plugin's definition is its own, so the rule that no operation names a plugin holds: the bus fills every event's
`publisher` with the identity of the plugin whose definition published it, and a listener can ignore a publisher it does
not trust. Delivery is at most once and never makes a publisher wait. Each subscription holds a bounded queue, a full
one drops its oldest event, and the next event its listener hears carries how many were dropped since the one before.
Events one publisher sends on one topic are heard in the order sent; across publishers there is no order. The payload is
copied whole when it is published, so the publisher's tree may go at once; a payload past a fixed count of nodes or
bytes is refused, so a tree that shares a subtree, which the value tree forbids, cannot make the copy expand.

The standard serves it itself: `event_bus.h` is the bus a host program runs, one per run, in C, so the declaration
check, the queue bound, the dropped count and the order are decided once for every language; the bus also refuses to
open a topic outside the grammar or under `weivel`, so a program that skipped validation cannot. The program makes
each plugin whose manifest declares any event its own definition, offers it under `weivel.events` beside what the
plugin's scope answers, and closes it with that scope, after which its subscriptions hear nothing and `publish` and
`subscribe` are refused; a plugin declaring no events is offered none. Once the plugin is deactivated and can call
nothing more, the program forgets its events, which frees the last of them. The bus owns no thread: it calls the
program's `wake` when a queue stops being empty, and the program delivers on its own thread, after each activation,
after an action, before each tick and whenever woken while it serves, so a listener runs on the program's thread and
never on the publisher's. One delivery hears only what was queued when it began, so listeners publishing to each other
cannot hold the program, and a delivery that leaves events queued wakes the program again, so none waits for something
else to deliver it. After a subscription's release returns, its listener is never heard again; a release from inside
that listener's own `hear` takes effect when `hear` returns. How many events a queue holds is the host's: its `start`
answer's `event_queue_capacity`, 64 when it is 0.

## Calls between programs

A plan may also name what crosses to host programs in other processes (see [wire.md](wire.md)). `exports` lists
capabilities the program serves: each names capability ids, the endpoint it listens at and the session's secret, and
the program serves every implementation its own plugins provide of those capabilities to whoever proves it holds the
secret, never one it holds only as an import, so no cycle of programs forms. `imports` lists endpoints to connect to,
each with its secret: the program reads what the other side exports and stands a mirror plugin for it in its own core,
so a plugin consuming the capability resolves it as any other. Both are appended after `event_queue_capacity`, so a
plan from a provider compiled before them names none, and both are the provider's to decide, endpoint and secret
included, as which plugins to activate already is: a secret of 32 to 256 bytes from the operating system's random
source, and an endpoint named at random, both new for each session.

An import of the plan is connected before the plugins start, so it holds them up for as long as the other program lets
it. A **join** does not: `tick` may answer `joins`, each one more import with an `id` the provider chose, and the program
connects to it while its plugins go on. It tells `joined` how far each is:

| state | what it means |
|---|---|
| `CONNECTING` | the program took it |
| `LISTED` | the other program's list was read and every mirror of it is active or refused; `capabilities` says what now stands |
| `NOT_OPENED` | this program had no memory or no thread to try, or cannot carry calls between programs at all, as the detail says, which says nothing of the other one |
| `ENDED` | the connection is over and its mirror plugins are released, so the same plugin names may stand again; `why` says the reason and `was_listed` whether it had listed before |

The program may call `joined` on any thread, but never during another call into the provider, and each call sees what
the one before wrote. The program decides nothing and tries nothing again by itself: a provider that wants another
attempt answers another join, under another id, since the same endpoint may be tried again. Before a mirror of the new
join can take the name of an old one, the old join has to be told as `ENDED`, so a provider waits for that word. A stop
ends every attempt still under way and tells nothing more. The program overwrites its copy of a join's secret once it
has connected or given up; the provider's own copy is the provider's to overwrite. `joins` and `joined` came with
revision 2 of `weivel.host`, each at the end of a struct that carries its size: a program built before them hands `tick`
an answer too short to hold `joins`, by which a provider that needs them knows it and refuses.

## The value tree

`value.h` defines one typed tree for data a definition only stores or hands back and whose shape belongs to someone
else, such as a setting's value or a plugin's props. A field whose shape the definition decides is typed by its own
struct, never by this. It is the tree a description's `value` kind names, so every binding knows one shape for it. A
number is a finite double, so an integer is exact only up to 2^53; a text is well-formed UTF-8 with no NUL; a list or a
record holds its nodes in order, each record key once; and every node is reached exactly once from its root, so no node
is shared and none lies on a cycle. Nesting is bounded, which also bounds every walk over a tree. A provider owns a tree
until the consumer hands it to the definition's release for it.
