"""Generate the Windows icon and PNG from the canonical Waveledge SVG."""

import struct
from pathlib import Path

from PySide6.QtCore import QByteArray, QBuffer, QIODevice, QRectF, Qt
from PySide6.QtGui import QColor, QGuiApplication, QImage, QPainter
from PySide6.QtSvg import QSvgRenderer


ASSETS = Path(__file__).resolve().parents[1] / "assets"
SIZES = (16, 24, 32, 48, 64, 128, 256)


def render_tile(renderer, size):
    scale = 4
    pixels = size * scale
    image = QImage(pixels, pixels, QImage.Format_ARGB32_Premultiplied)
    image.fill(Qt.transparent)
    painter = QPainter(image)
    painter.setRenderHint(QPainter.Antialiasing)
    painter.scale(scale, scale)
    painter.setPen(Qt.NoPen)
    painter.setBrush(QColor("#111113"))
    painter.drawRoundedRect(QRectF(0, 0, size, size), size * .2, size * .2)
    renderer.render(painter, QRectF(0, 0, size, size))
    painter.end()
    return image.scaled(size, size, Qt.KeepAspectRatio, Qt.SmoothTransformation)


def png_bytes(image):
    data = QByteArray()
    buffer = QBuffer(data)
    buffer.open(QIODevice.WriteOnly)
    if not image.save(buffer, "PNG"):
        raise RuntimeError("Could not encode the Waveledge icon")
    return bytes(data)


def main():
    app = QGuiApplication([])
    renderer = QSvgRenderer(str(ASSETS / "waveledge.svg"))
    if not renderer.isValid():
        raise ValueError("The Waveledge SVG is invalid")
    frames = [png_bytes(render_tile(renderer, size)) for size in SIZES]
    offset = 6 + 16 * len(frames)
    directory = bytearray(struct.pack("<HHH", 0, 1, len(frames)))
    for size, frame in zip(SIZES, frames):
        directory.extend(struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(frame), offset))
        offset += len(frame)
    (ASSETS / "waveledge.ico").write_bytes(directory + b"".join(frames))
    (ASSETS / "waveledge.png").write_bytes(frames[-1])


if __name__ == "__main__":
    main()
