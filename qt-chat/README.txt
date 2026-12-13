EVOTE Chat - Qt desktop client for PHP-IRChat
=============================================

A small Qt 5.12 (C++) desktop client that connects to your PHP-IRChat server through its HTTP API
(the token API added in the PHP update). Login, channels, live messages, sending, PMs, away.

BUILD
-----
Needs Qt 5.12+ (modules: core gui widgets network). No other dependencies.
  qmake chat-client.pro
  make
  ./evote-chat            (macOS: open evote-chat.app)

USE
---
- Enter the Server URL (the full .../index.php of your chat) and a nickname, click Connect. The server
  URL and nick are remembered between runs.
- Left: your channels (and PM tabs as "@nick"). Click one to switch to it.
- Centre: the message view. System lines are grey, /me actions are italic, normal lines show the nick.
- Right: who's in the channel (@ = operator, + = voice, "(away)" if away).
- Bottom: type a message and press Enter or click Send. Slash-commands work exactly like the web UI:
  /join #chan, /msg nick text, /me ..., /nick ..., /topic ..., /register <pass>, /identify <pass>,
  /list, /who, /help, etc. (the server handles them; the client just sends the text).
- "Away" checkbox toggles your away status (set_away).
- "Disconnect" logs out and returns to the login screen.

HOW IT TALKS TO THE SERVER
--------------------------
- login -> gets a token; every later call sends it, so no browser session is needed.
- It polls channel_time (cheap) every 2 seconds and only fetches messages when something new exists,
  then calls `messages` with the last id it has seen (so it never refetches or double-shows a line).
- send / set_active / set_away / users / state are the other calls. All of this is in src/chatapi.*,
  which you can reuse for a headless/bot client too.

FILES
-----
  src/chatapi.*     the API client (blocking calls with a timeout; returns parsed JSON)
  src/mainwindow.*  the GUI (login page + chat page)
  src/main.cpp      entry point

TESTED
------
- API layer against a live PHP-IRChat server: login/token, send, message round-trip (decrypted),
  channel_time, set_away on/off, state, and a /join command through send - all pass.
- The GUI end to end: logs in, shows another user's messages (including a /me action), sends its own
  message and shows it, lists users and channels. (See screenshots/.)
