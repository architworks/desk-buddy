// The microphone. Hears "Hey Buddy", and where a question starts and ends.
// No sound leaves this file until state.c calls ears_send.
#pragma once

void ears_init(void);
void ears_rest(void);          // only listen for "Hey Buddy"
void ears_follow_up(void);     // also notice someone talking: NOTE_SPEECH or NOTE_NO_SPEECH
void ears_send(int turn);      // send the question. Ends with NOTE_SPEECH_DONE or NOTE_NO_SPEECH
float ears_loudness(void);      // 0 to 1, for the bars while listening
