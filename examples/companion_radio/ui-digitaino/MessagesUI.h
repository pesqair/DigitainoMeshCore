#pragma once

// The Messages section: conversations, chat, message actions, replies, quick-reply
// management, recipient picker and keyboard. One screen with a stack of views.

#include <Mesh.h>
#include <helpers/ContactInfo.h>
#include <helpers/ChannelDetails.h>
#include <helpers/ui/UIScreen.h>
#include "ChatView.h"
#include "Conversations.h"
#include "Keyboard.h"
#include "QuickReplies.h"

class UITask;
struct MessageLogEntry;

class MessagesScreen : public UIScreen {
public:
  explicit MessagesScreen(UITask* task, DisplayDriver* display);

  // Shows the conversations, with the newest one selected.
  void open();
  // The reply list for a contact. Back from there returns to the page below (Contacts).
  void openReply(const ContactInfo& contact);
  // Asks whether to send our position to a contact. "No" returns to the page below.
  void openLocation(const ContactInfo& contact);
  void reset();

  bool isAtTop() const { return _depth == 0; }
  // Only looking at messages: a weather alert may take the screen
  bool isIdle() const { return view() == V_CHATS || view() == V_CHAT; }
  bool isKeyboard() const { return view() == V_KEYBOARD; }
  bool isTyping() const { return isKeyboard() && !_confirming; }
  // Something was typed that would be lost; a text that was filled in for the user is not
  bool hasDraft() const { return isKeyboard() && _kb.len > 0 && strcmp(_kb.text, _kb_initial) != 0; }

  int render(DisplayDriver& display) override;
  bool handleInput(char c) override;

private:
  enum View : uint8_t { V_CHATS, V_CHAT, V_ACTIONS, V_DETAILS, V_REPLY, V_MANAGE, V_ITEM, V_PICKER, V_KEYBOARD, V_COUNT };
  enum Action : uint8_t { A_REPLY, A_REPLY_PRIVATELY, A_DETAILS, A_RESEND, A_COUNT };

  // Who the next message goes to. Filled when the reply list opens and never derived again:
  // sending checks that this very contact or channel still exists.
  struct Target {
    ConvId conv;
    uint8_t id[PUB_KEY_SIZE];   // the contact's whole public key, or the channel's secret
    char name[44];
  };

  struct DetailRow {
    char text[48];
    const uint8_t* hop;         // hash of the repeater on this row, or NULL
    uint8_t hop_len;
  };

  struct ChannelRow {
    uint8_t idx;
    uint8_t key[CONV_KEY_LEN];  // start of its secret: the slot can get another channel
  };

  static const uint8_t MAX_PEOPLE = 64;
  static const uint8_t MAX_DEPTH = 8;

  UITask* _task;
  DisplayDriver* _display;

  View _stack[MAX_DEPTH];
  uint8_t _depth;               // index of the current view
  uikit::ListState _list[V_COUNT];

  Conversation _convs[CONV_MAX];
  uint8_t _conv_count;
  bool _new_selected;           // in Chats: "+ New message" rather than _conv
  ConvId _conv;                 // the conversation selected in Chats, and the open one

  ChatState _chat;
  ConvTracker _tracker;
  bool _follow;                 // was on the newest message when another one came
  ChatMsg _chat_msgs[CONV_MAX];
  char _chat_text[CONV_MAX][180];
  uint8_t _chat_pos[CONV_MAX];  // log positions, valid until the log changes

  uint32_t _msg_serial;         // the message the action sheet and the details are about
  Action _actions[A_COUNT];
  uint8_t _action_count;
  uint8_t _sender_key[PUB_KEY_SIZE];   // for A_REPLY_PRIVATELY
  uint8_t _hop[4], _hop_len;    // repeater on the selected details row, as last drawn

  Target _target;
  char _prefill[CONV_NAME_LEN + 3];    // "@name " or empty

  bool _pick_people;
  ChannelRow _channels[MAX_GROUP_CHANNELS];
  uint8_t _channel_count;
  uint8_t _people[MAX_PEOPLE][CONV_KEY_LEN];
  uint8_t _people_count;

  KeyboardState _kb;
  char _kb_initial[QUICK_REPLY_MAX_TEXT + 1];   // the text it was opened with
  bool _kb_saves;               // to the quick replies, instead of sending
  uint8_t _item;                // the quick reply being changed
  bool _kb_edits;               // _item, instead of adding one

  uikit::ConfirmState _confirm; // over V_ITEM, V_REPLY (location) or V_KEYBOARD
  bool _confirming;
  bool _only_location;          // V_REPLY was opened just to ask for the location

  View view() const { return _stack[_depth]; }
  void push(View v);
  void pop(uint8_t levels = 1);
  void leave();
  void showChat(const ConvId& conv);

  bool sync(bool rendering);
  bool syncChats();
  bool syncChat(bool rendering);
  const MessageLogEntry& entryAt(uint8_t pos) const;
  MessageLogEntry* selectedMessage();
  void fillChatMsg(uint8_t i, const MessageLogEntry& e);

  void translate(char* dest, const char* src, size_t n);
  static bool channelExists(int idx, ChannelDetails& ch);
  static bool personOf(const ConvId& id, ContactInfo& ci);
  static void convName(const ConvId& id, char* buf, size_t n);
  bool setTarget(const ConvId& id);
  void openReplyList(const char* prefill);
  void openKeyboard(const char* initial, uint8_t max_len, bool saves);
  bool sendText(const char* text, const char* ok_alert, const char* failed_alert);
  void ask(const char* question);
  bool hasFix();
  bool sendPosition();

  uint8_t rowCount();
  static void rowCallback(void* ctx, uint8_t i, char* text, size_t text_n, char* right, size_t right_n);
  void row(uint8_t i, char* text, size_t text_n, char* right, size_t right_n);
  uint8_t detailRow(const MessageLogEntry& e, int want, DetailRow& out);
  int resolveRepeater(const uint8_t* hash, uint8_t len, ContactInfo& out);
  void loadPeople();
  void loadChannels();

  void enterRow(uint8_t i);
  void openActions(const MessageLogEntry& e);
  void performAction(Action a);
  void resend();
  void followHop();
  void findPath();
  void keyboardInput(char c);
};
