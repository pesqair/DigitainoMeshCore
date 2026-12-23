#include "MessagesUI.h"

#include <RTClib.h>
#include <helpers/AdvertDataHelpers.h>
#include "../MyMesh.h"
#include "target.h"
#include "UITask.h"

using namespace uikit;

static const int ALERT_MS = 800;

// Rows of the reply list around the quick replies
static const uint8_t REPLY_TYPE = 0, REPLY_FIRST = 1;

MessagesScreen::MessagesScreen(UITask* task, DisplayDriver* display) : _task(task), _display(display) {
  reset();
}

// ---- Views ----

void MessagesScreen::reset() {
  _depth = 0;
  _stack[0] = V_CHATS;
  memset(_list, 0, sizeof(_list));
  _conv_count = 0;
  _new_selected = true;
  _conv = convPerson(NULL, NULL);
  _chat = {};
  _tracker = {};
  _follow = false;
  _msg_serial = 0;
  _action_count = 0;
  _hop_len = 0;
  memset(&_target, 0, sizeof(_target));
  _prefill[0] = 0;
  _pick_people = false;
  _channel_count = _people_count = 0;
  keyboardOpen(_kb, NULL, 0);
  _kb_initial[0] = 0;
  _kb_saves = _kb_edits = false;
  _item = 0;
  _confirm = {};
  _confirming = false;
  _only_location = false;
}

void MessagesScreen::push(View v) {
  if (_depth + 1 >= MAX_DEPTH) return;
  _stack[++_depth] = v;
  _list[v] = {};
  _confirming = false;
  _task->guardEnter();
}

void MessagesScreen::pop(uint8_t levels) {
  _confirming = false;
  _task->guardEnter();
  if (levels > _depth) {
    leave();
    return;
  }
  _depth -= levels;
  // The quick replies may have changed, and another row under the cursor would send something
  if (view() == V_REPLY) _list[V_REPLY] = {};
}

// Back at the first view
void MessagesScreen::leave() {
  bool from_contacts = _stack[0] == V_REPLY;
  reset();
  if (from_contacts) _task->backToNodes();
  else _task->closePage();
}

void MessagesScreen::open() {
  reset();
  ConvLog log = _task->msgLog();
  if (log.count > 0) {
    _new_selected = false;
    _conv = log.at(log.ctx, 0)->conv;
  }
}

void MessagesScreen::openReply(const ContactInfo& contact) {
  reset();
  if (!setTarget(convPerson(contact.id.pub_key, contact.name))) return;
  _stack[0] = V_REPLY;
  _task->showMessages();
}

void MessagesScreen::showChat(const ConvId& conv) {
  _depth = 0;
  _stack[0] = V_CHATS;
  _list[V_CHATS] = {};
  _conv = conv;
  _new_selected = false;
  _tracker = {};
  _follow = false;
  _only_location = false;
  push(V_CHAT);
}

// ---- Following the log ----

const MessageLogEntry& MessagesScreen::entryAt(uint8_t pos) const {
  ConvLog log = _task->msgLog();
  return *static_cast<const MessageLogEntry*>(log.at(log.ctx, pos));
}

// The message the action sheet and the details are about, NULL if it left the log
MessageLogEntry* MessagesScreen::selectedMessage() {
  int pos = convFindSerial(_task->msgLog(), _msg_serial);
  return pos >= 0 ? const_cast<MessageLogEntry*>(&entryAt(pos)) : NULL;
}

// Brings the view up to date with the log, which may have changed at any moment. False if
// what was selected is gone: a key pressed for it must not act on something else.
bool MessagesScreen::sync(bool rendering) {
  switch (view()) {
    case V_CHATS: return syncChats();
    case V_CHAT:  return syncChat(rendering);
    case V_ACTIONS:
    case V_DETAILS:
      if (selectedMessage()) return true;
      while (view() != V_CHAT) pop();
      _task->showAlert("Message expired", 1200);
      syncChat(rendering);
      return false;
    default: return true;
  }
}

bool MessagesScreen::syncChats() {
  _conv_count = convList(_task->msgLog(), _convs);
  ListState& list = _list[V_CHATS];
  bool found = true;
  int sel = 0;
  if (!_new_selected) {
    sel = convFind(_convs, _conv_count, _conv) + 1;
    if (sel == 0) {   // its last message left the log: select what is in its place now
      found = false;
      sel = list.sel < _conv_count ? list.sel : _conv_count;
      if (sel > 0) _conv = _convs[sel - 1].id;
      else _new_selected = true;
    }
  }
  list.sel = sel;
  listClamp(list, _conv_count + 1, LIST_ROWS);
  return found;
}

void MessagesScreen::fillChatMsg(uint8_t i, const MessageLogEntry& e) {
  ChatMsg& m = _chat_msgs[i];
  char* text = _chat_text[i];
  translate(text, e.text, sizeof(_chat_text[i]));
  if (e.resent) {
    size_t len = strlen(text);
    snprintf(text + len, sizeof(_chat_text[i]) - len, " (TX: #%u)", e.tx_count);
  }
  m.text = text;
  m.mark[0] = 0;
  if (e.is_sent) {
    if (!e.isChannel() && e.delivered) strcpy(m.mark, "(D)");
    else if (e.heard_repeats > 0) snprintf(m.mark, sizeof(m.mark), "(%u)", e.heard_repeats);
    else strcpy(m.mark, "(-)");
  } else if (e.path_len > 0 && e.path_len != 0xFF) {
    snprintf(m.mark, sizeof(m.mark), "<%02X>", e.path[(e.path_len - 1) * e.path_hash_size]);
  }
}

// Only a drawn message counts as seen: following to the newest one and marking it read
// happen while rendering, which stops when the display is off.
bool MessagesScreen::syncChat(bool rendering) {
  ConvLog log = _task->msgLog();
  uint8_t shown = _tracker.count;
  uint8_t count = convMessages(log, _conv, _chat_pos);
  ConvChange change = convTrack(_tracker, log, _chat_pos, count);
  bool on_newest = _chat.sel + 1 >= shown;
  bool gone = shown > 0 && _chat.sel < change.removed_front;

  for (uint8_t i = 0; i < count; i++) fillChatMsg(i, entryAt(_chat_pos[i]));
  ChatModel m = { "", count, _chat_msgs };
  chatClamp(_chat, m, change.removed_front, change.added_end);
  if (shown > 0 && change.added_end > 0 && on_newest) _follow = true;

  if (rendering) {
    if (_follow) {
      chatOpen(_chat, m);
      _follow = false;
      _task->guardEnter();   // Enter was meant for the message before
    }
    if (count > 0 && _chat.sel == count - 1) _task->markRead(_conv);
  }
  return !gone;
}

// ---- Names and recipients ----

void MessagesScreen::translate(char* dest, const char* src, size_t n) {
  if (_display) _display->translateUTF8ToBlocks(dest, src, n);
  else StrHelper::strncpy(dest, src, n);
}

// The firmware reports all slots, also the empty ones
bool MessagesScreen::channelExists(int idx, ChannelDetails& ch) {
  if (!the_mesh.getChannel(idx, ch)) return false;
  if (ch.name[0]) return true;
  for (size_t i = 0; i < sizeof(ch.channel.secret); i++) {
    if (ch.channel.secret[i]) return true;
  }
  return false;
}

// The contact of a conversation: only if there is exactly one that it can be
bool MessagesScreen::personOf(const ConvId& id, ContactInfo& ci) {
  if (id.has_key) return the_mesh.lookupUniqueContact(id.key, CONV_KEY_LEN, ci) == 1;
  if (!id.name[0]) return false;
  ContactInfo c;   // by name, only people: a repeater can be called the same
  int matches = 0;
  for (int i = 0; i < the_mesh.getNumContacts(); i++) {
    if (the_mesh.getSavedContact(i, c) && c.type == ADV_TYPE_CHAT && strcmp(c.name, id.name) == 0) {
      ci = c;
      matches++;
    }
  }
  return matches == 1;
}

// As UTF-8. If another contact has the same name, "[3F2A] Name" tells them apart.
void MessagesScreen::convName(const ConvId& id, char* buf, size_t n) {
  if (id.channel_idx >= 0) {
    ChannelDetails ch;
    bool same = channelExists(id.channel_idx, ch) && (!id.has_key || memcmp(ch.channel.secret, id.key, CONV_KEY_LEN) == 0);
    const char* name = same ? ch.name : id.name;
    if (name[0]) snprintf(buf, n, "%s", name);
    else snprintf(buf, n, "Ch %d", id.channel_idx);
    return;
  }
  char name[sizeof(ContactInfo::name)];
  ContactInfo ci;
  StrHelper::strncpy(name, personOf(id, ci) ? ci.name : id.name, sizeof(name));
  if (id.has_key) {
    for (int i = 0; i < the_mesh.getNumContacts(); i++) {
      if (the_mesh.getSavedContact(i, ci) && strcmp(ci.name, name) == 0 && memcmp(ci.id.pub_key, id.key, CONV_KEY_LEN) != 0) {
        snprintf(buf, n, "[%02X%02X] %s", id.key[0], id.key[1], name);
        return;
      }
    }
  }
  snprintf(buf, n, "%s", name);
}

bool MessagesScreen::setTarget(const ConvId& id) {
  Target t;
  memset(&t, 0, sizeof(t));
  if (id.channel_idx >= 0) {
    ChannelDetails ch;
    if (!channelExists(id.channel_idx, ch) || (id.has_key && memcmp(ch.channel.secret, id.key, CONV_KEY_LEN) != 0)) {
      _task->showAlert("No channel", ALERT_MS);
      return false;
    }
    static_assert(sizeof(ch.channel.secret) <= sizeof(t.id), "a channel secret must fit in Target::id");
    memcpy(t.id, ch.channel.secret, sizeof(ch.channel.secret));
    t.conv = convChannel(id.channel_idx, t.id, ch.name);
  } else {
    ContactInfo ci;
    if (!personOf(id, ci)) {
      _task->showAlert("Contact not found", ALERT_MS);
      return false;
    }
    memcpy(t.id, ci.id.pub_key, PUB_KEY_SIZE);
    t.conv = convPerson(t.id, ci.name);
  }
  convName(t.conv, t.name, sizeof(t.name));
  _target = t;
  _prefill[0] = 0;
  return true;
}

// ---- Sending ----

// To _target, and to nothing else. On success the chat is shown; otherwise the view stays,
// so that typed text is not lost.
bool MessagesScreen::sendText(const char* text, const char* ok_alert, const char* failed_alert) {
  const ConvId& to = _target.conv;
  bool ok;
  if (to.channel_idx >= 0) {
    ChannelDetails ch;
    if (!channelExists(to.channel_idx, ch) || memcmp(ch.channel.secret, _target.id, sizeof(ch.channel.secret)) != 0) {
      _task->showAlert("No channel", ALERT_MS);
      return false;
    }
    uint32_t ts = the_mesh.getRTCClock()->getCurrentTimeUnique();
    ok = the_mesh.sendGroupMessage(ts, ch.channel, the_mesh.getNodePrefs()->node_name, text, strlen(text));
    the_mesh.queueSentChannelMessage(to.channel_idx, ts, text, strlen(text));
    // After a failure the last hash belongs to an earlier message
    _task->addToMsgLog("You", text, true, 0, to.channel_idx, NULL, NULL, ok ? the_mesh.getLastSentHash() : NULL);
  } else {
    ContactInfo ci;
    if (the_mesh.lookupUniqueContact(_target.id, PUB_KEY_SIZE, ci) != 1) {
      _task->showAlert("Contact not found", ALERT_MS);
      return false;
    }
    uint32_t ts = the_mesh.getRTCClock()->getCurrentTimeUnique();
    uint32_t expected_ack = 0, est_timeout = 0;
    ok = the_mesh.sendMessageTracked(ci, ts, 0, text, expected_ack, est_timeout) != MSG_SEND_FAILED;
    the_mesh.registerExpectedAck(expected_ack, NULL);
    // Note: DM sync to companion app not supported - protocol has no outgoing flag
    _task->addToMsgLog("You", text, true, 0, -1, ci.name, NULL, the_mesh.getLastSentHash(), expected_ack, ci.id.pub_key);
  }
  _task->notify(UIEventType::ack);
  _task->showAlert(ok ? ok_alert : failed_alert, ALERT_MS);
  showChat(_target.conv);
  return true;
}

void MessagesScreen::ask(const char* question) {
  _confirm.question = question;
  _confirm.yes_selected = false;
  _confirming = true;
  _task->guardEnter();
}

// False after showing why there is no position to send
bool MessagesScreen::hasFix() {
#if ENV_INCLUDE_GPS == 1
  LocationProvider* nmea = sensors.getLocationProvider();
  if (nmea != NULL && nmea->isValid()) return true;
  _task->showAlert("No GPS fix", ALERT_MS);
#else
  _task->showAlert("GPS not enabled", ALERT_MS);
#endif
  return false;
}

bool MessagesScreen::sendPosition() {
  if (!hasFix()) return false;
#if ENV_INCLUDE_GPS == 1
  LocationProvider* nmea = sensors.getLocationProvider();
  char text[48];
  snprintf(text, sizeof(text), "GPS: %.6f, %.6f", nmea->getLatitude() / 1000000.0, nmea->getLongitude() / 1000000.0);
  if (_target.conv.channel_idx >= 0) return sendText(text, "Sent!", "Send failed");
  return sendText(text, "GPS DM Sent!", "GPS DM failed");
#else
  return false;
#endif
}

void MessagesScreen::openLocation(const ContactInfo& contact) {
  if (!hasFix()) return;   // before anything that is open here is lost
  reset();
  if (!setTarget(convPerson(contact.id.pub_key, contact.name))) return;
  _stack[0] = V_REPLY;
  _only_location = true;
  ask("Send location?");
  _task->showMessages();
}

// The same text again, tracked in the same log entry
void MessagesScreen::resend() {
  MessageLogEntry* e = selectedMessage();
  if (!e) return;
  if (!e->canResend()) {   // an ACK or a repeat came in since the sheet was opened
    _task->showAlert(e->delivered ? "Already delivered" : "Already repeated", 1200);
    pop();
    return;
  }
  if (!setTarget(e->conv)) return;

  bool ok;
  uint32_t expected_ack = 0;
  uint32_t ts = the_mesh.getRTCClock()->getCurrentTimeUnique();
  if (e->isChannel()) {
    ChannelDetails ch;
    the_mesh.getChannel(e->conv.channel_idx, ch);
    ok = the_mesh.sendGroupMessage(ts, ch.channel, the_mesh.getNodePrefs()->node_name, e->text, strlen(e->text));
  } else {
    ContactInfo ci;
    if (the_mesh.lookupUniqueContact(_target.id, PUB_KEY_SIZE, ci) != 1) return;
    uint32_t est_timeout = 0;
    ok = the_mesh.sendMessageTracked(ci, ts, 0, e->text, expected_ack, est_timeout) != MSG_SEND_FAILED;
  }
  if (!ok) {   // nothing went out: the entry still describes the last transmission
    _task->showAlert("Resend failed", ALERT_MS);
    return;
  }
  if (!e->isChannel()) {
    the_mesh.registerExpectedAck(expected_ack, NULL);
    e->addExpectedAck(expected_ack);
  }
  e->tx_count++;
  e->resent = true;
  memcpy(e->packet_hash, the_mesh.getLastSentHash(), MAX_HASH_SIZE);
  _task->showAlert("Resent!", ALERT_MS);
  pop();
}

// ---- Rows ----

uint8_t MessagesScreen::rowCount() {
  switch (view()) {
    case V_CHATS:   return _conv_count + 1;
    case V_ACTIONS: return _action_count;
    case V_DETAILS: {
      MessageLogEntry* e = selectedMessage();
      DetailRow r;
      return e ? detailRow(*e, -1, r) : 0;
    }
    case V_REPLY:   return REPLY_FIRST + quickReplyCount() + 2;
    case V_MANAGE:  return 1 + quickReplyCount();
    case V_ITEM:    return 2;
    case V_PICKER:  return _pick_people ? _people_count : _channel_count;
    default:        return 0;
  }
}

void MessagesScreen::rowCallback(void* ctx, uint8_t i, char* text, size_t text_n, char* right, size_t right_n) {
  ((MessagesScreen*)ctx)->row(i, text, text_n, right, right_n);
}

void MessagesScreen::row(uint8_t i, char* text, size_t text_n, char* right, size_t right_n) {
  static const char* const ACTION_LABELS[A_COUNT] = { "Reply", "Reply privately", "Details", "Resend" };
  char name[sizeof(Target::name)];
  const char* label = "";
  switch (view()) {
    case V_CHATS: {
      if (i == 0) { label = "+ New message"; break; }
      const Conversation& c = _convs[i - 1];
      convName(c.id, name, sizeof(name));
      label = name;
      uint32_t now = the_mesh.getRTCClock()->getCurrentTime();
      if (now <= CLOCK_SET_AFTER || c.timestamp <= CLOCK_SET_AFTER) formatUnread(right, right_n, c.unread);
      else formatUnreadAge(right, right_n, c.unread, now > c.timestamp ? now - c.timestamp : 0);
      break;
    }
    case V_ACTIONS:
      label = ACTION_LABELS[_actions[i]];
      break;
    case V_DETAILS: {
      MessageLogEntry* e = selectedMessage();
      DetailRow r;
      r.text[0] = 0;
      if (e) detailRow(*e, i, r);
      translate(text, r.text, text_n);
      return;
    }
    case V_REPLY:
      if (i == REPLY_TYPE) label = "Type a message";
      else if (i < REPLY_FIRST + quickReplyCount()) label = quickReplyText(i - REPLY_FIRST);
      else label = i == REPLY_FIRST + quickReplyCount() ? "Send location" : "Manage quick replies";
      break;
    case V_MANAGE:
      label = i == 0 ? "+ Add" : quickReplyText(i - 1);
      break;
    case V_ITEM:
      label = i == 0 ? "Edit" : "Delete";
      break;
    case V_PICKER:
      if (_pick_people) {
        convName(convPerson(_people[i], "(removed)"), name, sizeof(name));
      } else {
        convName(convChannel(_channels[i].idx, _channels[i].key, "(removed)"), name, sizeof(name));
      }
      label = name;
      break;
    default: break;
  }
  translate(text, label, text_n);
}

// Resolve a path-hop hash (from a message's stored path) to a unique contact.
// Message paths often carry only 1 byte per hop, which is ambiguous when two
// repeaters share that byte (e.g. 0xAB = ABBA and K5TDC). So: try the hop's own
// bytes first; if that's not unique, borrow a richer advertised hash from the
// matching signal-table entry (discovery gives repeaters 2-3 byte hashes). Returns
// 1 = unique (out filled), 0 = no match, 2 = ambiguous (don't guess a target).
int MessagesScreen::resolveRepeater(const uint8_t* hash, uint8_t len, ContactInfo& out) {
  int m = the_mesh.lookupUniqueContact(hash, len, out);
  if (m == 1) return 1;
  // Enrich short/ambiguous hops from the signal table (all bytes of the hop match, and more).
  for (uint8_t i = 0; i < _task->_signal_count; i++) {
    const DigitainoUI::SignalEntry& se = _task->_signals[i];
    if (se.id_len > len && memcmp(se.id_hash, hash, len) == 0) {
      int m2 = the_mesh.lookupUniqueContact(se.id_hash, se.id_len, out);
      if (m2 == 1) return 1;
      if (m2 >= 2) m = 2;
    }
  }
  return m;  // 0 = none, 2 = ambiguous
}

static void hashHex(char* buf, const uint8_t* hash, uint8_t len) {
  for (uint8_t b = 0; b < len; b++) snprintf(buf + 2 * b, 3, "%02X", hash[b]);
}

// Fills `out` with row `want` (none if -1) and returns the number of rows. The rows that
// can appear while the list is open come last.
uint8_t MessagesScreen::detailRow(const MessageLogEntry& e, int want, DetailRow& out) {
  int n = 0;
  char name[sizeof(Target::name)];
  char hex[9];
  out.hop = NULL;
  out.hop_len = 0;
  #define LINE(...) do { if (n++ == want) snprintf(out.text, sizeof(out.text), __VA_ARGS__); } while (0)

  if (e.timestamp > CLOCK_SET_AFTER) {
    static const char* const months[] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
    DateTime dt(e.timestamp + _task->tzSecs());
    LINE("%02d-%s %02d:%02d", dt.day(), months[dt.month() - 1], dt.hour(), dt.minute());
  } else {
    LINE("Time: unknown");
  }

  if (e.is_sent) LINE("From: You");
  else if (e.isChannel()) LINE("From: %s", convChannelSender(e.text, name, sizeof(name)) ? name : "someone");
  else if (n++ == want) {
    convName(e.conv, name, sizeof(name));
    snprintf(out.text, sizeof(out.text), "From: %s", name);
  }

  if (!e.is_sent && !e.isChannel()) LINE("To: You");
  else if (n++ == want) {
    convName(e.conv, name, sizeof(name));
    snprintf(out.text, sizeof(out.text), "To: %s", name);
  }

  if (e.is_sent) LINE("Hops: local");
  else if (e.path_len == 0xFF) LINE("Hops: DM (direct)");
  else if (e.path_len == 0) LINE("Hops: 0 (direct)");
  else LINE("Hops: %d", e.path_len);

  if (!e.is_sent && e.path_len != 0xFF) {
    for (int i = 0; i < e.path_len; i++) {
      if (n++ != want) continue;
      // The repeater's name only if exactly one contact matches, else its hash
      ContactInfo ci;
      out.hop = &e.path[i * e.path_hash_size];
      out.hop_len = e.path_hash_size;
      int m = resolveRepeater(out.hop, out.hop_len, ci);
      hashHex(hex, out.hop, out.hop_len);
      snprintf(out.text, sizeof(out.text), "Hop %d: %s%s", i + 1, m == 1 ? ci.name : hex, m == 2 ? " (ambig)" : "");
    }
  }
  if (!e.is_sent && e.rssi != 0) LINE("Signal: %d/%.1f", e.rssi, e.snr_x4 / 4.0f);

  if (e.is_sent && !e.isChannel()) {
    if (e.delivered) LINE("Delivered");
    else if (e.expected_ack != 0) LINE("Pending...");
    if (e.delivered && e.rssi != 0) LINE("ACK Signal: %d/%.1f", e.rssi, e.snr_x4 / 4.0f);
  }
  if (e.is_sent && e.heard_repeats > 0) {
    LINE("Repeats: %d", e.heard_repeats);
    if (e.repeat_rssi != 0) LINE("Signal: %d/%.1f", e.repeat_rssi, e.repeat_snr_x4 / 4.0f);
    for (int i = 0; i < e.repeat_path_len; i++) {   // the repeaters we heard ourselves
      if (e.repeat_path_rssi[i] == 0 || n++ != want) continue;
      out.hop = &e.repeat_path[i * e.repeat_path_hash_size];
      out.hop_len = e.repeat_path_hash_size;
      hashHex(hex, out.hop, out.hop_len);
      snprintf(out.text, sizeof(out.text), "[%s] %d/%.1f", hex, e.repeat_path_rssi[i], e.repeat_path_snr_x4[i] / 4.0f);
    }
  }
  #undef LINE
  return n;
}

// By key, because the positions in the contact table change
void MessagesScreen::loadPeople() {
  uint16_t sorted[MAX_PEOPLE];
  int n = _task->sortedPeople(sorted, MAX_PEOPLE);
  ContactInfo ci;
  _people_count = 0;
  for (int i = 0; i < n; i++) {
    if (the_mesh.getSavedContact(sorted[i], ci)) memcpy(_people[_people_count++], ci.id.pub_key, CONV_KEY_LEN);
  }
}

void MessagesScreen::loadChannels() {
  ChannelDetails ch;
  _channel_count = 0;
  for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
    if (!channelExists(i, ch)) continue;
    ChannelRow& r = _channels[_channel_count++];
    r.idx = i;
    memcpy(r.key, ch.channel.secret, CONV_KEY_LEN);
  }
}

// ---- Drawing ----

int MessagesScreen::render(DisplayDriver& display) {
  _display = &display;
  char title[sizeof(Target::name) + 4], buf[sizeof(title)];

  if (view() == V_KEYBOARD) {
    if (_kb_saves) strcpy(title, "Quick reply");
    else snprintf(title, sizeof(title), "To %s", _target.name);
    translate(buf, title, sizeof(buf));
    renderKeyboard(display, _kb, buf, _kb_saves ? "save" : "send");
    if (_confirming) drawConfirm(display, _confirm, KB_CONFIRM_Y);
    return 5000;
  }

  // Before the status bar, which shows the unread count. If another row gets selected because
  // the old one is gone, Enter was not meant for it.
  if (!sync(true)) _task->guardEnter();
  if (view() == V_DETAILS) followHop();
  bool animated = _task->drawStatusBar(display);

  const char* right = NULL;
  const char* empty = NULL;
  strcpy(title, "Details");
  switch (view()) {
    case V_CHATS:   strcpy(title, "Messages"); break;
    case V_CHAT:
    case V_ACTIONS: convName(_conv, title, sizeof(title)); break;
    case V_REPLY:   snprintf(title, sizeof(title), "To %s", _target.name); break;
    case V_MANAGE:  strcpy(title, "Quick replies"); break;
    case V_ITEM:    StrHelper::strncpy(title, quickReplyText(_item), sizeof(title)); break;
    case V_PICKER:
      strcpy(title, _pick_people ? "To person" : "To channel");
      right = _pick_people ? "< Channels" : "People >";
      empty = _pick_people ? "No contacts" : "No channels";
      break;
    default: break;
  }
  translate(buf, title, sizeof(buf));

  if (view() == V_CHAT) {
    ChatModel m = { buf, _tracker.count, _chat_msgs };
    renderChat(display, _chat, m);
  } else {
    ListState& list = _list[view()];
    ListSource src = { rowCount(), rowCallback, this };
    listClamp(list, src.count, LIST_ROWS);
    drawListScreen(display, buf, right, src, list, empty);
  }

  if (view() == V_DETAILS) {   // Enter acts on the repeater that is on screen
    MessageLogEntry* e = selectedMessage();
    DetailRow r;
    if (e) detailRow(*e, _list[V_DETAILS].sel, r);
    _hop_len = e && r.hop ? r.hop_len : 0;
    if (_hop_len > sizeof(_hop)) _hop_len = sizeof(_hop);
    if (_hop_len) memcpy(_hop, r.hop, _hop_len);
  }
  // The location question leaves the header visible: it says who would get it
  if (_confirming) drawConfirm(display, _confirm, view() == V_REPLY ? LIST_Y : STATUS_BAR_H + 1);
  // Ages, marks and details change without a new message
  bool live = view() == V_CHATS || view() == V_CHAT || view() == V_DETAILS;
  return animated || live ? 1000 : 5000;
}

// ---- Keys ----

bool MessagesScreen::handleInput(char c) {
  uint8_t key = (uint8_t)c;
  if (view() == V_KEYBOARD) {
    keyboardInput(c);
    return true;
  }
  if (_confirming) {
    ConfirmResult r = confirmKey(_confirm, c);
    if (r == CONFIRM_NONE) return true;
    _confirming = false;
    _task->guardEnter();
    if (view() == V_REPLY) {   // send the location
      bool sent = r == CONFIRM_YES && sendPosition();
      if (!sent && _only_location) leave();
    } else if (r == CONFIRM_YES) {   // delete a quick reply
      bool ok = quickReplyDelete(_item);
      _task->showAlert(ok ? "Deleted!" : "Save failed", ALERT_MS);
      if (ok) {
        pop();
        _list[V_MANAGE] = {};   // not on the reply that took its place
      }
    }
    return true;
  }

  if (!sync(false)) return true;

  if (view() == V_CHAT) {
    ChatModel m = { "", _tracker.count, _chat_msgs };
    ChatResult r = chatKey(_chat, m, c);
    if (_chat.sel + 1 < _tracker.count && (key == KEY_UP || key == KEY_DOWN)) _follow = false;
    if (r == CHAT_ACTIONS) {
      openActions(entryAt(_chat_pos[_chat.sel]));
    } else if (r == CHAT_EXIT) {
      pop();
    } else if (r == CHAT_PREV || r == CHAT_NEXT) {
      _conv_count = convList(_task->msgLog(), _convs);
      if (convStep(_convs, _conv_count, _conv, r == CHAT_NEXT ? 1 : -1)) {
        _tracker = {};
        _follow = false;
        _task->guardEnter();
      }
    }
    return true;
  }

  ListState& list = _list[view()];
  listClamp(list, rowCount(), LIST_ROWS);
  if (listKey(list, c, LIST_ROWS)) {
    if (view() == V_CHATS) {
      _new_selected = list.sel == 0;
      if (!_new_selected) _conv = _convs[list.sel - 1].id;
    } else if (view() == V_DETAILS) {
      _hop_len = 0;   // render() notes the one on the new row
    }
  } else if (key == KEY_CANCEL) {
    pop();
  } else if (key == KEY_ENTER) {
    if (list.count > 0) enterRow(list.sel);
  } else if (view() == V_PICKER && (key == KEY_LEFT || key == KEY_RIGHT)) {
    _pick_people = !_pick_people;
    if (_pick_people) loadPeople();
    else loadChannels();
    list = {};
    _task->guardEnter();
  }
  return true;
}

void MessagesScreen::enterRow(uint8_t i) {
  switch (view()) {
    case V_CHATS:
      if (_new_selected) {
        _pick_people = false;
        loadChannels();
        push(V_PICKER);
      } else {
        _tracker = {};
        _follow = false;
        push(V_CHAT);
      }
      break;
    case V_ACTIONS:
      performAction(_actions[i]);
      break;
    case V_DETAILS:
      findPath();
      break;
    case V_REPLY: {
      uint8_t replies = quickReplyCount();
      if (i == REPLY_TYPE) {
        int max_len = KB_MAX_TEXT;
        // The channel message carries our name, and whatever doesn't fit would be cut
        if (_target.conv.channel_idx >= 0) max_len -= strlen(the_mesh.getNodePrefs()->node_name) + 2;
        openKeyboard(_prefill, max_len, false);
      } else if (i < REPLY_FIRST + replies) {
        bool channel = _target.conv.channel_idx >= 0;
        sendText(quickReplyText(i - REPLY_FIRST), channel ? "Sent!" : "DM Sent!", channel ? "Send failed" : "DM failed");
      } else if (i == REPLY_FIRST + replies) {
        if (hasFix()) ask("Send location?");
      } else {
        push(V_MANAGE);
      }
      break;
    }
    case V_MANAGE:
      if (i > 0) {
        _item = i - 1;
        push(V_ITEM);
      } else if (quickRepliesFull()) {
        _task->showAlert("Presets full!", ALERT_MS);
      } else {
        _kb_edits = false;
        openKeyboard(NULL, QUICK_REPLY_MAX_TEXT, true);
      }
      break;
    case V_ITEM:
      if (i == 0) {
        _kb_edits = true;
        openKeyboard(quickReplyText(_item), QUICK_REPLY_MAX_TEXT, true);
      } else {
        ask("Delete reply?");
      }
      break;
    case V_PICKER:
      if (setTarget(_pick_people ? convPerson(_people[i], NULL) : convChannel(_channels[i].idx, _channels[i].key, NULL))) push(V_REPLY);
      break;
    default: break;
  }
}

void MessagesScreen::openActions(const MessageLogEntry& e) {
  _msg_serial = e.serial;
  _action_count = 0;
  _actions[_action_count++] = A_REPLY;
  char name[CONV_NAME_LEN];
  ContactInfo ci;
  if (e.isChannel() && !e.is_sent && convChannelSender(e.text, name, sizeof(name)) && personOf(convPerson(NULL, name), ci)) {
    memcpy(_sender_key, ci.id.pub_key, PUB_KEY_SIZE);
    _actions[_action_count++] = A_REPLY_PRIVATELY;
  }
  _actions[_action_count++] = A_DETAILS;
  if (e.canResend()) _actions[_action_count++] = A_RESEND;
  push(V_ACTIONS);
}

void MessagesScreen::performAction(Action a) {
  const MessageLogEntry* e = selectedMessage();
  if (!e) return;
  switch (a) {
    case A_REPLY: {
      if (!setTarget(e->conv)) break;
      char name[CONV_NAME_LEN];
      if (e->isChannel() && !e->is_sent && convChannelSender(e->text, name, sizeof(name))) {
        snprintf(_prefill, sizeof(_prefill), "@%s ", name);
      }
      push(V_REPLY);
      break;
    }
    case A_REPLY_PRIVATELY:
      if (setTarget(convPerson(_sender_key, NULL))) push(V_REPLY);
      break;
    case A_DETAILS:
      _hop_len = 0;
      push(V_DETAILS);
      break;
    case A_RESEND:
      resend();
      break;
    default: break;
  }
}

// Rows can appear above a repeater while the details are open: keep the cursor on it
void MessagesScreen::followHop() {
  const MessageLogEntry* e = selectedMessage();
  if (!e || _hop_len == 0) return;
  ListState& list = _list[V_DETAILS];
  DetailRow r;
  uint8_t count = detailRow(*e, list.sel, r);
  auto same = [&]() { return r.hop && r.hop_len == _hop_len && memcmp(r.hop, _hop, _hop_len) == 0; };
  if (same()) return;
  for (uint8_t i = 0; i < count; i++) {
    detailRow(*e, i, r);
    if (!same()) continue;
    list.sel = i;
    listClamp(list, count, LIST_ROWS);
    return;
  }
}

// To the repeater on the selected details row
void MessagesScreen::findPath() {
  if (_hop_len == 0 || _hop[0] == 0) return;
  ContactInfo ci;
  int m = resolveRepeater(_hop, _hop_len, ci);
  if (m != 1) {
    char alert[24];
    snprintf(alert, sizeof(alert), m == 0 ? "Unknown repeater %02X" : "Ambiguous ID %02X", _hop[0]);
    _task->showAlert(alert, 1000);
    return;
  }
  uint32_t est_timeout;
  if (the_mesh.sendPathFind(ci, est_timeout) == MSG_SEND_FAILED) {
    _task->showAlert("Send failed", ALERT_MS);
    return;
  }
  _task->showPathSearch(ci, est_timeout);   // Back from there returns to these details
}

void MessagesScreen::openKeyboard(const char* initial, uint8_t max_len, bool saves) {
  keyboardOpen(_kb, initial, max_len);
  StrHelper::strncpy(_kb_initial, _kb.text, sizeof(_kb_initial));
  _kb_saves = saves;
  push(V_KEYBOARD);
}

void MessagesScreen::keyboardInput(char c) {
  if (_confirming) {   // discard the text
    ConfirmResult r = confirmKey(_confirm, c);
    if (r == CONFIRM_NONE) return;
    _confirming = false;
    _task->guardEnter();
    if (r == CONFIRM_YES) pop();
    return;
  }
  KbResult r = keyboardKey(_kb, c);
  if (r == KB_BACK) {
    if (hasDraft()) ask("Discard text?");
    else pop();
  } else if (r == KB_SUBMIT) {
    if (_kb_saves) {
      bool ok = _kb_edits ? quickReplySet(_item, _kb.text) : quickReplyAdd(_kb.text);
      _task->showAlert(ok ? "Preset saved!" : "Save failed", ALERT_MS);
      if (ok) pop(_kb_edits ? 2 : 1);   // to the management list
    } else {
      bool channel = _target.conv.channel_idx >= 0;
      sendText(_kb.text, channel ? "Sent!" : "DM Sent!", channel ? "Send failed" : "DM failed");
    }
  }
}
