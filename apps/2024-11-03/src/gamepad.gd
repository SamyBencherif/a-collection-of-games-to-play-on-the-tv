extends Node
# Gamepad controls for the Pi. The game reads the keyboard and mouse (WASD, Space, mouse look,
# left click), so controller input is turned into those keys and mouse events. Every connected
# controller can steer. Added for the Pi; the game's own scripts are unchanged.

const LOOK_SPEED := 2500.0      # mouse pixels per second with the right stick fully over (about 140 degrees)
const DEADZONE := 0.2
const PRESS := 0.5              # how far a stick or trigger goes before it counts as pressed

var axes := {}                  # device -> axis -> value
var buttons := {}               # device -> button -> pressed
var keys_down := {}             # keys this script is holding down
var throwing := false


func _ready() -> void:
	process_mode = Node.PROCESS_MODE_ALWAYS


func _input(event: InputEvent) -> void:
	if event is InputEventJoypadMotion:
		axes.get_or_add(event.device, {})[event.axis] = event.axis_value
	elif event is InputEventJoypadButton:
		buttons.get_or_add(event.device, {})[event.button_index] = event.pressed
	else:
		return
	# The game looks around and throws only once the mouse is captured; with a pad, capture at once
	if Input.mouse_mode != Input.MOUSE_MODE_CAPTURED:
		Input.mouse_mode = Input.MOUSE_MODE_CAPTURED


func _axis(a: int) -> float:
	var best := 0.0
	for d in axes:
		var v: float = axes[d].get(a, 0.0)
		if absf(v) > absf(best):
			best = v
	return best


func _button(b: int) -> bool:
	for d in buttons:
		if buttons[d].get(b, false):
			return true
	return false


func _key(k: Key, down: bool) -> void:
	if keys_down.get(k, false) == down:
		return
	keys_down[k] = down
	var e := InputEventKey.new()
	e.keycode = k
	e.physical_keycode = k
	e.pressed = down
	Input.parse_input_event(e)


func _process(delta: float) -> void:
	var lx := _axis(JOY_AXIS_LEFT_X)
	var ly := _axis(JOY_AXIS_LEFT_Y)
	_key(KEY_W, ly < -PRESS or _button(JOY_BUTTON_DPAD_UP))
	_key(KEY_S, ly > PRESS or _button(JOY_BUTTON_DPAD_DOWN))
	_key(KEY_A, lx < -PRESS or _button(JOY_BUTTON_DPAD_LEFT))
	_key(KEY_D, lx > PRESS or _button(JOY_BUTTON_DPAD_RIGHT))
	_key(KEY_SPACE, _button(JOY_BUTTON_A))

	var look := Vector2(_axis(JOY_AXIS_RIGHT_X), _axis(JOY_AXIS_RIGHT_Y))
	if look.length() > DEADZONE:
		var amount := (look.length() - DEADZONE) / (1.0 - DEADZONE)
		var m := InputEventMouseMotion.new()
		m.relative = look.normalized() * amount * amount * LOOK_SPEED * delta
		Input.parse_input_event(m)

	var throw := _axis(JOY_AXIS_TRIGGER_RIGHT) > PRESS or _button(JOY_BUTTON_RIGHT_SHOULDER) \
		or _button(JOY_BUTTON_X) or _button(JOY_BUTTON_B)
	if throw != throwing:
		throwing = throw
		var b := InputEventMouseButton.new()
		b.button_index = MOUSE_BUTTON_LEFT
		b.pressed = throw
		b.button_mask = MOUSE_BUTTON_MASK_LEFT if throw else 0
		Input.parse_input_event(b)
