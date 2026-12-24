# Tutorial 9: Running a Dedicated Server

This tutorial addresses two readers: a player who wishes to run a server for friends, and a developer who publishes a game with public servers. No programming is required.

---

## Step 1: Describe the Server

Create `server.json` in an otherwise empty folder:

```json
{
  "name": "Ada's arena",
  "port": 7777,
  "maxPlayers": 16,
  "scene": "slate",
  "password": "choose a long one"
}
```

Omit `password` to admit everybody. The most important further settings:

| Setting | Meaning | Default |
|---|---|---|
| `gameId` | Must equal the id that the game uses | empty |
| `publicListing` | Appear in searches | `false` |
| `directory` | List service for players everywhere; the publisher of the game provides its address | empty |
| `reconnectSeconds` | How long a disconnected player's place is kept | 60 |
| `allowGuests` | Admit players without a device key or account | `false` |
| `whitelist` | Admit only the players in `server.whitelist.json` | `false` |

---

## Step 2: Start

```bash
./build/Bird test/multiplayer.dart "" --server server.json
```

The log shows the address and the key of the server. Two files appear beside `server.json`:

- **`server.key`** proves to players that this is the same server as yesterday. Keep a copy, and show that file to nobody. Without it, returning players are refused, and every player counts as a stranger.
- **`server.bans.json`** appears with the first ban.

The password rests in `server.json` as plain text, so let nobody else read that folder. The server itself retains only a hash, and transmits neither.

---

## Step 3: Let Players In

Players at home reach the server at once. For players elsewhere, two doors must open, both for **UDP**, never TCP:

1. **The firewall of the computer.** Windows asks upon the first start; permit private networks, and public ones only if necessary. On Linux: `sudo ufw allow 7777/udp`.
2. **The router.** Its settings contain a page named *Port forwarding*. Forward UDP port 7777 to the computer that runs the server.

Friends then join your public address:

```bash
./build/Bird test/multiplayer.dart "" --connect 203.0.113.5:7777 --name Bob --ask-password
```

Include the key from the log in your invitation, and let friends add `--fingerprint <key>`; no impostor can then intervene, not even on the first visit.

Some providers assign no public address of your own (*carrier-grade NAT*). No setting helps in that case; rent a small server instead.

---

## Step 4: Govern

Type into the terminal of the server:

```text
players
kick 3 please rejoin with another name
ban 3 7d cheating
banip 3 cheating
unban device:4be1...
allow device:9c02... Bob
level desert
say The server restarts in five minutes
stop
```

- `ban` names the player's identity, which outlives a change of name. A determined player can delete that identity; `banip` also names the address, which a household shares and which may pass to somebody else.
- `allow` puts a player on the whitelist, which takes effect with `"whitelist": true`. The log names every player who was refused, together with the id to type.
- These commands work in this terminal alone. To govern from afar, connect to the computer through SSH and run the server inside `tmux` or `screen`.

---

## Step 5: Appear in the Server Browser

```json
{ "name": "Ada's arena", "publicListing": true, "directory": "list.example.com" }
```

The log soon reports `Listed at list.example.com`, or explains that players outside cannot reach the port. In the latter case, return to Step 3. Whoever finds the server learns its name, level, number of players, and address.

---

## For Publishers: Run the List Service

One small service lists the servers of all your games. Create `directory.json` on a computer with a public address:

```json
{ "port": 7778 }
```

```bash
./build/Bird --directory directory.json
```

1. Open UDP port 7778, and keep a copy of `directory.key`.
2. Build the address and the key from the log into your game, as `directory` and `directoryKey` of `Net.findServers`. Players then verify the list from their first search onward.
3. Give the address to those who run servers. A server on the same computer as the list must use the public address as well, not `127.0.0.1`; otherwise players receive the latter.

The service stores nothing but address, key, and game id of connected servers, and only in memory. After a restart, all servers return by themselves within five minutes.
