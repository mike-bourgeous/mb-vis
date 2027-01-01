/*
 * Keyboard and mouse events, without anything specific to a window system.
 */
#ifndef MB_VIS_INPUT_H_
#define MB_VIS_INPUT_H_

enum input_type {
	INPUT_KEY,
	INPUT_BUTTON_DOWN,
	INPUT_BUTTON_UP,
	INPUT_MOTION,
};

// Other keys are the lowercase character for the key, e.g. 'a' or ' '.
enum input_key {
	KEY_OTHER = 0x100,
	KEY_ESCAPE,
	KEY_ENTER,
	KEY_HOME,
	KEY_END,
	KEY_F1, // followed by the rest in order
	KEY_F2,
	KEY_F10 = KEY_F1 + 9,
	KEY_F11,
	KEY_F12,
};

struct input_event {
	enum input_type type;
	int key;    // For INPUT_KEY
	int button; // 1 to 3 are left, middle, and right, 4 and 5 scroll, and 8 and 9 are back and forward
	int x, y;   // In pixels from the top left
	unsigned int shift:1;
	unsigned int control:1;
	unsigned int alt:1;
};

// Handles an event, for window_poll.
void handle_input(const struct input_event *event);

#endif /* MB_VIS_INPUT_H_ */
