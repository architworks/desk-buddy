// Decides what the buddy is doing. The other parts never decide for themselves:
// they post a note here, and the notes are handled one at a time.
#pragma once

typedef enum {
    NOTE_WIFI_UP, NOTE_WIFI_DOWN,
    NOTE_LINK_UP, NOTE_LINK_DOWN,
    NOTE_MESSAGE,           // text: a message from the server
    NOTE_WAKE,              // "Hey Buddy" was heard
    NOTE_NOTHING_YET,       // "Hey Buddy", then a pause
    NOTE_SPEECH,            // someone started talking in the follow-up window
    NOTE_SPEECH_DONE,       // number: 1 if it was cut off for being too long
    NOTE_NO_SPEECH,         // nobody said anything
    NOTE_PLAYED,            // number: the turn whose sound has all been played
    NOTE_BUTTON, NOTE_BUTTON_HELD,
    // Fingers on the screen
    NOTE_TALK,              // tapped his face: listen
    NOTE_STOP,              // stop talking, listening or ringing
    NOTE_LATER,             // ring again in five minutes
    NOTE_PAGE,              // number: a page_id_t to open. NO_PAGE closes it
    NOTE_BUSY,              // someone is using the page, so leave it open
    NOTE_MORE_TIME, NOTE_CANCEL_TIMER, NOTE_SWITCH_ALARM,   // number: its id
    NOTE_STOPWATCH,
    NOTE_SETTINGS,          // save them
} note_t;

void state_start(void);
void state_post(note_t note, int number);
void state_post_text(note_t note, char *text);   // text from malloc, freed by state.c
