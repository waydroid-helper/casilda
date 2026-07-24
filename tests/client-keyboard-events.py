#!/bin/python3
import gi

gi.require_version("Gtk", "4.0")
from gi.repository import GLib, Gtk, Gio


class MyApplication(Gtk.Application):
    def __init__(self):
        super().__init__(application_id="ar.xjuan.Casilda.EventTest", flags=Gio.ApplicationFlags.NON_UNIQUE)
        GLib.set_application_name("Casilda Event Test")

    def do_activate(self):
        self.window = Gtk.ApplicationWindow(application=self, title="Casilda Event Test")
        self.keyboard = self.window.get_display().get_default_seat().get_keyboard()

        box = Gtk.Box (orientation=Gtk.Orientation.VERTICAL, spacing=12)

        box.append(Gtk.Entry())
        box.append(Gtk.Label(label="Some test text you can select to test the clipboard", selectable=True))

        self.press_label = Gtk.Label(halign=Gtk.Align.START, selectable=True)
        self.release_label = Gtk.Label(halign=Gtk.Align.START, selectable=True)
        self.mod_label = Gtk.Label(halign=Gtk.Align.START, selectable=True)
        self.click_label = Gtk.Label(halign=Gtk.Align.START, selectable=True)

        box.append(self.press_label)
        box.append(self.release_label)
        box.append(self.mod_label)
        box.append(self.click_label)

        self.window.set_child(box)

        key = Gtk.EventControllerKey(propagation_phase=Gtk.PropagationPhase.CAPTURE)
        key.connect("key-pressed", self.handle_key_pressed)
        key.connect("key-released", self.handle_key_released)
        key.connect("modifiers", self.handle_modifiers)
        self.window.add_controller(key)


        click = Gtk.GestureClick()
        click.connect("released", self.click_released)
        self.window.add_controller(click)


        self.window.present()

    def handle_key_pressed(self, controller, keyval, keycode, state):
        self.press_label.set_text(f"EventControllerKey::key-pressed\n\t{keyval=} {keycode=}\n\t{state=}\n\t{self.keyboard.props.modifier_state=}")
        return False

    def handle_key_released(self, controller, keyval, keycode, state):
        self.release_label.set_text(f"EventControllerKey::key-released\n\t{keyval=} {keycode=}\n\t{state=}\n\t{self.keyboard.props.modifier_state=}")
        return False

    def handle_modifiers(self, controller, state):
        self.mod_label.set_text(f"EventControllerKey::modifiers\n\t{state}\n\t{self.keyboard.props.modifier_state=}")
        return False

    def click_released(self, controller, n, x, y):
        self.click_label.set_text(f"GestureClick::released\n\t{n=} {x=} {y=}\n\t{self.keyboard.props.modifier_state=}")


app = MyApplication()
app.run()
