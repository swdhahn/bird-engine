# Tutorial 10: The Trial Before a Release

Automated tests simulate the network. They cannot judge a router, a firewall, or whether a game feels right. This checklist covers what remains; allow about an hour, two computers, and one friend elsewhere.

Preparation: install the same build on both computers, and note its commit. **A** is the computer that runs the server, **B** the other.

---

## Part 1: Two Computers at Home

On A:

```bash
./build/Bird test/multiplayer.dart "" --server server.json --record trial-a.birdrec
```

with this `server.json`:

```json
{ "name": "Trial", "scene": "slate", "publicListing": true, "reconnectSeconds": 60 }
```

- [ ] The firewall of A asks for permission on the first start. Permit private networks.
- [ ] On B, start `./build/Bird test/multiplayer.dart ""` and press *Find servers*. "Trial" appears.
- [ ] B joins from that list. A second window on A joins with `--connect 127.0.0.1 --name Ada --temporary-identity`.
- [ ] Walk and jump on both. One's own figure obeys at once; the other moves smoothly, with swinging limbs.
- [ ] Press V, and drive. Steering responds at once, and both screens show the car in the same place after it stops.
- [ ] Type `level desert` into the terminal of A. Both players arrive there.
- [ ] Unplug the network cable of B, or switch off its wireless network, for 20 seconds. After its return, press *Rejoin*. B regains the same colour and place.
- [ ] Type `players`, then `ban <id> 1h trial`. B is removed and refused upon return. `unban <player id>` admits B again.
- [ ] Press F3 on B. The delay stays below 10 ms, and losses stay near zero.

## Part 2: Over the Internet

1. Forward the UDP port on the router of A, as [Tutorial 9](09_dedicated_server.md) explains.
2. Set a long `password` in `server.json`, and restart the server with a new recording name.
3. Send your friend the address, the password, and the key from the log. Use a channel that you both trust.

Your friend starts:

```bash
./build/Bird test/multiplayer.dart "" --connect <address>:7777 --fingerprint <key> --ask-password --name Bo --record trial-b.birdrec
```

- [ ] A wrong password is refused, and the correct one admits.
- [ ] Walking and driving feel immediate for both, despite the delay that F3 shows.
- [ ] Visible corrections of one's own figure or car are rare. Collisions between two moving cars may cause them.
- [ ] Play for 20 minutes. Neither the delay nor the memory of the server grows.
- [ ] Stop the server with `stop`. The friend sees the reason.

## Part 3: The Public List

Only necessary if you intend to publish. It requires a computer with a public address.

- [ ] Run the list service on that computer, as Tutorial 9 describes, and name its address as `directory` in `server.json`.
- [ ] The log of the server reports `Listed at ...`.
- [ ] Close the forwarded port, and restart the server. The log now explains that players outside cannot reach the port, and the server is not listed.

---

## When Something Goes Wrong

1. Note the time, what each person saw, and the figures of F3. Then end the session, so that the recordings are complete.
2. Repeat the session on the computer that recorded it, with the same build:

   ```bash
   ./build/Bird test/multiplayer.dart "" --replay trial-a.birdrec
   ```

3. If the fault recurs, attach a debugger and replay again. If only one side shows it, replay the recording of that side.

A recording contains names, player ids, and all messages. Ask everybody before you record. Delete each `.birdrec` file and its `.birdrec.key` once the fault is solved.
