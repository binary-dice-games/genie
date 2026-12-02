"""The loading screen's progress bar (spec/35_async_loading)."""
from genie import Behaviour


class ProgressBar(Behaviour):
    def on_load_progress(self, info):
        done = int(info['progress'] * 20)
        self.object.text.text = '[' + '#' * done + '.' * (20 - done) + ']  ' + str(int(info['progress'] * 100)) + '%'
