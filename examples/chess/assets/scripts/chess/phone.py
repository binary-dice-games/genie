"""Phones: larger buttons and windows, and the bar's buttons beside the board, which
then has the whole height. On a computer the interface stays as it is in the scene."""
import genie
from genie import Behaviour, vec2

# How much larger each window is; most then just fit in the height.
WINDOWS = {'SinglePanelWindow': 1.6, 'SettingsPanelWindow': 1.36, 'PickerPanelWindow': 1.36, 'CreditsPanelWindow': 1.5,
           'JoinPanelWindow': 1.6, 'GameMenuWindow': 1.8, 'ConfirmResignWindow': 1.8, 'PromotionPanelWindow': 1.8,
           'ResultPanelWindow': 1.16}
MENU = ['SinglePlayer', 'LocalGame', 'HostGame', 'JoinGame', 'OpenSettings', 'Credits', 'Quit']
TOP, BOTTOM = 112.0, 352.0      # the room for the buttons of the main menu


class Phone(Behaviour):
    def on_start(self):
        if not genie.platform.mobile:
            return
        setattr(self.object.get_component('UiCanvasComponent'), 'match', 1.0)      # always 360 units high
        for name in WINDOWS:
            window = genie.scene.find(name)
            if window:
                window.pose.set_scale(WINDOWS[name], WINDOWS[name])
        if genie.scene.find('GameTitle'):
            self.main_menu()
        else:
            self.game()

    def main_menu(self):
        names = [n for n in MENU if genie.scene.find(n).visible]        # main_menu.py hides some
        step = (BOTTOM - TOP) / len(names)
        high = min(40.0, step - 4)
        for i in range(len(names)):
            self.button(names[i], vec2(-95, TOP + i * step), vec2(95, TOP + i * step + high))

    def game(self):
        genie.scene.find('TopBar').get_component('SpriteComponent').color = [1.0, 1.0, 1.0, 0.0]
        self.button('MenuButton', vec2(4, 4), vec2(116, 40))
        self.button('ViewTop', vec2(-118, 4), vec2(-62, 34))
        self.button('ViewIso', vec2(-58, 4), vec2(-2, 34))
        self.button('Depth2D', vec2(-118, 38), vec2(-62, 68))
        self.button('Depth3D', vec2(-58, 38), vec2(-2, 68))
        self.lower('CapturedPanel', 44.0)
        self.lower('HistoryPanel', 72.0)
        status = genie.scene.find('Status').get_component('UiRectComponent')
        status.offset_min, status.offset_max = vec2(-130, 1), vec2(130, 17)

    def lower(self, name, y):
        rect = genie.scene.find(name).get_component('UiRectComponent')
        rect.offset_min = vec2(rect.offset_min.x, y)

    def button(self, name, low, high):
        button = genie.scene.find(name)
        rect = button.get_component('UiRectComponent')
        rect.offset_min, rect.offset_max = low, high
        button.find_child('Label').text.font_size = 20.0      # twice its pixels: still sharp
