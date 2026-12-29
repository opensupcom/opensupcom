# Reporting a bug

Bug reports are welcome under [Issues](https://github.com/opensupcom/opensupcom/issues). Look into the
[known issues](known-issues.md) first. Everybody can read a report, so look through what you attach.

**Not there:** a map, another file or a message from the network that crashes the game. That may be a security hole;
[SECURITY.md](../SECURITY.md) says how to tell us in private.

Please add:

1. **What you did, what you expected and what happened**, and how the original game behaves if you know.
2. **Whether you played with the original files or with FAF's**, which version, the name of the map, the factions and the
   options of the lobby, and about when in the game it was. Please do not attach files of the game.
3. **The log.** On macOS: in Finder, *Go > Go to Folder*, `~/Library/Logs/OpenSupcom`. `opensupcom.log` is from the last
   start. If you have started the game again since, `opensupcom.1.log` is the one before, and so on for five starts.
   It begins with your system, the kind of Mac, the versions of the game and of FAF, and names your graphics chip.
   - **What is replaced:** your home folder by `~`, the name of the user in other folders of the kind `/Users/name`, and
     network addresses of four numbers, like `192.0.2.20`.
   - **What can still be in it:** the names of players, maps and mods, folders outside your home folder, names of computers,
     network addresses of another kind (IPv6), and whatever a script of a map writes there. Delete what you do not want to
     show.
4. If the game closed by itself: the newest file that begins with `opensupcom` in `~/Library/Logs/DiagnosticReports`. macOS
   writes it, not we. It has the model of your Mac, a number that stands for this Mac, the names of the programs that started
   the game and the folders of its libraries, so look through it as well.
5. If it is about something you see: a picture of the game's window, not of the screen. Press `Cmd+Shift+4`, then Space, and
   click the window.

If it is about what units do, yours or the computer's, and it happens again: quit the game and start it in the Terminal, in
the folder where you built it, with `open build-rel/OpenSupcom.app --args --log-level debug`. Then the log has each building
site, repair and group of units too.

On Linux the log is in `~/.local/state/opensupcom`, on Windows in `%LOCALAPPDATA%\OpenSupcom\logs`.

**If it is about speed,** add a picture of the game's window with the chart that `Cmd+P` shows when you press it twice. It also
says which map, how many armies and what computer.
