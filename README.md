Quassel IRC
===============

[![Quassel CI Build Status][ci-badge]][ci-status-page]

[Quassel IRC][web-home] is a modern, cross-platform, distributed IRC client,
meaning that one (or multiple) client(s) can attach to and detach from a
central core -- much like the popular combination of screen and a text-based
IRC client such as WeeChat, but graphical.

Not only do we aim to bring a pleasurable, comfortable chatting experience to
all major platforms, but it's free - as in beer and as in speech, since we
distribute Quassel under [the GPL](https://www.gnu.org/licenses/gpl.html), and
you are welcome to download and see for yourself!

## Release notes
You can find the current release notes on the [Quassel IRC homepage][web-home],
as well as in this repository's [`ChangeLog`][repo-changelog].

## Downloading
Official, stable downloads are provided on the [Quassel IRC download page](https://quassel-irc.org/downloads).

Untested, automated builds are available [for Windows](https://nightly.link/quassel/quassel/workflows/main/master/Windows.zip ) and [for macOS](https://nightly.link/quassel/quassel/workflows/main/master/macOS.zip ).  More details at [the nightly.link page](https://nightly.link/quassel/quassel/workflows/main/master ), by `oprypin`.  Or, if you are logged in to GitHub, pick any build from the [GitHub Actions tab][ci-status-page].

Unofficial builds and testing versions are [contributed by several community members](https://bugs.quassel-irc.org/projects/quassel-irc/wiki#Unofficial-builds).

## Quick reference
We recommend reading the [getting started guide on the wiki](https://bugs.quassel-irc.org/projects/quassel-irc/wiki#Getting-started),
but in a pinch, these steps will do.

On first run of the Quassel core, it will wait for a client to connect
and present a wizard that will allow you to create the database and one admin
user for the core-side storage.

Once you've set up Quassel, you may:
* Add more users: `quasselcore --add-user`
* Change the password of an existing user: `quasselcore --change-userpass=username`
* See all available options: `quasselcore --help`

On some systems, you may need to specify `--configdir`, e.g.
`quasselcore --configdir=/var/lib/quassel [command]`.

To learn more, see [the Quassel project wiki](https://bugs.quassel-irc.org/projects/quassel-irc/wiki) for in-depth
documentation.

## Core database upgrades

SQLite and PostgreSQL upgrades commit each schema version together with
its migration statements. If an upgrade is interrupted, restart the Core
to retry from the last committed version. Recognized checkpoints written
by earlier releases resume at the next pending statement. An unrecognized
checkpoint stops the upgrade so that the existing database can be inspected.

SQL diagnostics include operation names and database error codes. The
Core omits SQL statements, bound values, and free-form database error text.

## Model Context Protocol

Start a configured core with `quasselcore --mcp` to enable HTTP MCP.
In the combined application, `--mcp` can start the HTTP listener
independently of the listener for Quassel clients.
The default listeners are loopback addresses on port 4243. Use
`--mcp-listen` and `--mcp-port` to change them. Non-loopback listeners
require a valid TLS certificate and key.

Send JSON-RPC requests with authenticated `POST /mcp`. If initialization
returns an `Mcp-Session-Id` header, send it with subsequent requests and
use authenticated `DELETE /mcp` to close the session. Sessions require
the same bearer credential that created them. HTTP event streaming is
unsupported. `GET /healthz` reports core readiness without credentials.

On Linux, FreeBSD, and macOS, `quasselcore --mcp-stdio` accepts one
newline-delimited JSON-RPC message per line, with a 1 MiB input limit.
Provide the bearer credential with `--mcp-token-file` or
`QUASSEL_MCP_TOKEN`. Protocol replies use stdout and diagnostics use
stderr. The core closes the transport if queued replies exceed 4 MiB.
To use the normal encrypted Quassel connection for MCP, start Core with
`--mcp-client-passthrough` and Client with `--mcp-passthrough-port 4243`.
Connect Client to Core over TLS. Copy the loopback URL shown in
**Settings → Remote Cores → MCP Tokens** into your MCP client on the
same machine. The URL is specific to the account and the Core's TLS
certificate. Refresh it if the certificate changes. Core only needs
its usual Quassel port for this mode. On Core, `--mcp`
independently enables direct HTTP or HTTPS access.

Create a token in Quassel Client under **Settings → Remote Cores → MCP
Tokens** while connected to an updated Core over TLS. The full token
appears once, in the Client that requested it. Other Client sessions for
the same account see only token metadata. The dialog offers a copyable
configuration when it can show an active relay or direct endpoint. A
passthrough token must belong to the account logged in to Core. Use the
Read scope for read-only access.

See [quasselcore-mcp(7)](data/quasselcore-mcp.7) for details.

## Getting involved

IRC is the preferred means of getting in touch with the developers.

The Quassel IRC Team can be contacted on **`Libera Chat/#quassel`**
(or **`#quassel.de`**).  If you have trouble getting Quassel to connect,
you can use [Libera Chat's web client](https://web.libera.chat/?channels=#quassel).

We always welcome new users in our channels!

You can learn more and reach out to us in several ways:
* [Visit our homepage][web-home]
* [Submit and browse issues on the bugtracker](https://bugs.quassel-irc.org)
  * GitHub issues are not used, but [pull requests](https://github.com/quassel/quassel/pull/new/master) are accepted!
* [Email the dev team - devel@quassel-irc.org][dev-email]

Thanks for reading,

~ *The Quassel IRC Team*

[web-home]: https://quassel-irc.org
[dev-email]: mailto:devel@quassel-irc.org
[repo-changelog]: ChangeLog
[ci-badge]: https://github.com/quassel/quassel/workflows/Quassel%20CI/badge.svg?branch=master
[ci-status-page]: https://github.com/quassel/quassel/actions?query=branch%3Amaster
