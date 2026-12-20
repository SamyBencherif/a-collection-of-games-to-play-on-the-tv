#pragma once
/* Loads sounds/NAME.wav for each name and starts playing to every sound output. */
void sound_start(const char *const *names, int count);
void sound_play(int index, float volume);
