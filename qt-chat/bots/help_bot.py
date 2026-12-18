# EVOTE Chat - example !help bot (miniPython)
#
# The chat calls on_message(channel, nick, text) for every new message from
# someone else: in the channel you are viewing, and in private messages
# (channel is then "@nick"). What you type yourself is passed in too (with
# your own nick) while "Bot sees what I type" is ticked - so you can use
# !away / !back yourself. The bot's own messages are never passed back in.
#
# Functions you can call:
#   send(text)              reply where the message came from
#   send_to(target, text)   "#channel", or a nick for a private message
#   set_away(1) / set_away(0), is_away()
#   my_nick(), current_channel()
#   print(...)              shows in the bot console under the editor
#   fetch(url, "handler")   download a web page without waiting; when it arrives the
#                           client calls handler(url, status, text) - status is the
#                           HTTP code, or 0 if it failed (text says why). send() in the
#                           handler replies where the original message came from.
#   run(command, "handler") run a program on this computer without waiting (only when
#                           "Allow system commands" is ticked in the Bot tab); when it
#                           ends the client calls handler(command, exit_code, output).
#                           exit_code -1 = could not start or took over 60 s.
#                           SAFETY: only run FIXED commands like below - never put text
#                           from the chat into a command.

OWNERS = []      # other nicks allowed to use !away / !back / !fetch / !uptime, e.g. ['alice']
                 # (you yourself always are)


def is_owner(nick):
    return nick == my_nick() or nick in OWNERS
stats = {'seen': 0, 'pings': 0}

print('help bot loaded for ' + my_nick())


def on_message(channel, nick, text):
    stats['seen'] = stats['seen'] + 1
    t = text.strip()

    # while you are away, answer private messages for you
    if is_away() and channel.startswith('@') and nick != my_nick() and not t.startswith('!'):
        send(my_nick() + ' is away right now - your message is saved.')
        return

    if not t.startswith('!'):
        return

    words = t.split()
    cmd = words[0].lower()

    if cmd == '!help':
        send('Commands: !help, !ping, !echo <text>, !stats, !away, !back, !fetch <url>, !uptime')
    elif cmd == '!ping':
        stats['pings'] = stats['pings'] + 1
        send('pong #' + str(stats['pings']))
    elif cmd == '!echo':
        if len(words) < 2:
            send('usage: !echo <text>')
        else:
            send(nick + ' said: ' + t[6:].strip())
    elif cmd == '!stats':
        send('seen ' + str(stats['seen']) + ' messages since the bot started')
    elif cmd == '!fetch':
        if not is_owner(nick):
            send('Sorry ' + nick + ', only my owner can do that.')
        elif len(words) < 2:
            send('usage: !fetch <url>')
        else:
            fetch(words[1], 'got_page')
            send('fetching ' + words[1] + ' ...')
    elif cmd == '!uptime':
        # a fixed command: nothing from the chat goes into it
        if not is_owner(nick):
            send('Sorry ' + nick + ', only my owner can do that.')
        else:
            run('uptime', 'got_uptime')
    elif cmd == '!away' or cmd == '!back':
        if not is_owner(nick):
            send('Sorry ' + nick + ', only my owner can do that.')
        elif cmd == '!away':
            set_away(1)
            send('Marked away.')
        else:
            set_away(0)
            send('Welcome back.')


def got_page(url, status, text):
    if status == 0:
        send('fetch failed: ' + text)
        return
    snippet = text.replace('\n', ' ').replace('\r', ' ').strip()
    if len(snippet) > 150:
        snippet = snippet[:150] + '...'
    send('HTTP ' + str(status) + ', ' + str(len(text)) + ' chars: ' + snippet)


def got_uptime(command, code, output):
    if code != 0:
        send('uptime failed: ' + output.strip()[:150])
    else:
        send('uptime: ' + output.strip()[:200])
