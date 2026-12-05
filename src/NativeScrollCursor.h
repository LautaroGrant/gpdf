#pragma once
#include <QCursor>
#include <QImage>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
namespace NativeScrollCursor {
enum Direction { Neutral, Up, Down, Left, Right, UpLeft, UpRight, DownLeft, DownRight };
Direction directionForOffset(QPoint offset, int deadZone);
QCursor cursor(Direction direction);
#ifdef Q_OS_WIN
HCURSOR handle(Direction direction);
#endif
}
