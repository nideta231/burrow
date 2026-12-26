"""The other app in run_dnd.py: the top half is a file to drag out, the bottom half logs what is dropped on it."""
import sys

from PyQt6.QtCore import QMimeData, Qt, QUrl
from PyQt6.QtGui import QDrag
from PyQt6.QtWidgets import QApplication, QLabel, QVBoxLayout, QWidget

log, files = sys.argv[1], sys.argv[2:]


def note(text):
    with open(log, "a") as f:
        f.write(text + "\n")


class Source(QLabel):
    def mouseMoveEvent(self, e):
        d = QDrag(self)
        m = QMimeData()
        m.setUrls([QUrl.fromLocalFile(p) for p in files])
        d.setMimeData(m)
        d.exec(Qt.DropAction.CopyAction | Qt.DropAction.MoveAction)
        note("source finished")


class Target(QLabel):
    def dragEnterEvent(self, e):
        e.acceptProposedAction()
        note("enter " + " ".join(e.mimeData().formats()))

    def dragLeaveEvent(self, e):
        note("leave")

    def dropEvent(self, e):
        for u in e.mimeData().urls():
            note("drop " + u.toLocalFile())
        e.acceptProposedAction()


app = QApplication(sys.argv[:1])
app.setApplicationName("dndpeer")
w = QWidget()
w.setWindowTitle("dndpeer")
box = QVBoxLayout(w)
box.setContentsMargins(0, 0, 0, 0)
for cls, text, colour in ((Source, "drag from here", "#446"), (Target, "drop here", "#464")):
    part = cls(text)
    part.setStyleSheet(f"background:{colour};color:white")
    part.setAlignment(Qt.AlignmentFlag.AlignCenter)
    box.addWidget(part, 1)
    if cls is Target:
        part.setAcceptDrops(True)
w.setGeometry(820, 0, 400, 600)
w.show()
note("ready " + app.platformName())
app.exec()
