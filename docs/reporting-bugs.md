# Reporting a bug

Bug reports are welcome under [Issues](https://github.com/opensupcom/opensupcom/issues). Look into the
[known issues](known-issues.md) first. Everybody can read a report, so look through what you attach.

**Not there:** a map, another file or a message from the network that crashes the game. That may be a security hole;
[SECURITY.md](../SECURITY.md) says how to tell us in private.

Please add:

1. **What you did, what you expected and what happened**, and how the original game behaves if you know.
2. **Whether you played with the original files or with FAF's**, which version, the name of the map, the factions and the
   options of the lobby, and about when in the game it was. Please do not attach files of the game.
3. **The log.** In the main menu click *Change...* in the OpenSupcom box, and then *Show the log*. The folder opens, and the log of
   your last match is selected. Without a menu: hold the Option key while OpenSupcom starts. The five starts before the present
   one are there, `opensupcom.1.log` is the newest of them.
   - **What is in it:** your system, the kind of Mac and its graphics chip, and the versions of the game and of FAF.
   - **What is replaced:** your home folder by `~`, the name of the user in other folders of the kind `/Users/name`, and
     network addresses of four numbers, like `192.0.2.20`.
   - **What can be in it as well:** the names of players, maps and mods, folders outside your home folder, names of computers,
     network addresses of another kind (IPv6), and whatever a script of a map writes there. Delete what you do not want to
     show.
4. If the game closed by itself: the newest file that begins with `opensupcom` in `~/Library/Logs/DiagnosticReports`. macOS
   writes it, not we. It has the model of your Mac, a number that stands for this Mac, the names of the programs that started
   the game and the folders of its libraries, so look through it as well.
5. If it is about something you see: a picture of the game's window, not of the screen. Press `Cmd+Shift+4`, then Space, and
   click the window.

If it is about what units do, yours or the computer's, and it happens again: tick *Detailed log for the next start* beside *Show
the log* and press *Continue*. The log then has each building site, repair and group of units too. The start after that is as
usual again.

The logs are in `~/Library/Logs/OpenSupcom`, on Linux in `~/.local/state/opensupcom` and on Windows in
`%LOCALAPPDATA%\OpenSupcom\logs`.

**If a replay stops because it became another match,** the log has a line that begins with `From tick`. It says when it happened
and in which part of the match, and it helps us most together with the replay itself.

**If it is about speed,** add a picture of the game's window with the chart that `Cmd+P` shows when you press it twice. It also
says which map, how many armies and what computer. The log says at the end of each match how even the frames were, in the
lines with `[frames]`.
