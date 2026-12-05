#include "NativeScrollCursor.h"
#include <QPixmap>
#include <array>

NativeScrollCursor::Direction NativeScrollCursor::directionForOffset(QPoint offset, int deadZone) {
    const int column=(offset.x()>deadZone)-(offset.x() < -deadZone)+1;
    const int row=(offset.y()>deadZone)-(offset.y() < -deadZone)+1;
    constexpr Direction directions[3][3]={{UpLeft,Up,UpRight},{Left,Neutral,Right},{DownLeft,Down,DownRight}};
    return directions[row][column];
}

namespace {
constexpr std::array<Qt::CursorShape,9> fallbackShapes={
    Qt::SizeVerCursor,Qt::SizeVerCursor,Qt::SizeVerCursor,Qt::SizeHorCursor,Qt::SizeHorCursor,
    Qt::SizeFDiagCursor,Qt::SizeBDiagCursor,Qt::SizeBDiagCursor,Qt::SizeFDiagCursor
};
}

#ifdef Q_OS_WIN
HCURSOR NativeScrollCursor::handle(Direction direction) {
    // Windows reader-mode cursors are shared system resources.
    static HMODULE module=LoadLibraryExW(L"user32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    static const auto handles=[] {
        constexpr std::array<int,9> resourceIds={32652,32655,32656,32657,32658,32659,32660,32661,32662};
        std::array<HCURSOR,resourceIds.size()> result{};
        if(module) for(size_t i=0;i<resourceIds.size();++i)
            result[i]=LoadCursorW(module,MAKEINTRESOURCEW(resourceIds[i]));
        return result;
    }();
    return handles.at(direction);
}
#endif
QCursor NativeScrollCursor::cursor(Direction direction) {
#ifdef Q_OS_WIN
    static const auto cursors=[] {
        std::array<QCursor,fallbackShapes.size()> result;
        for(size_t index=0;index<result.size();++index) {
            auto native=handle(Direction(index));
            auto image=native ? QImage::fromHICON(reinterpret_cast<HICON>(native)) : QImage();
            ICONINFO info{};
            if(!image.isNull() && GetIconInfo(native,&info)) {
                result[index]=QCursor(QPixmap::fromImage(image),int(info.xHotspot),int(info.yHotspot));
                if(info.hbmColor) DeleteObject(info.hbmColor);
                if(info.hbmMask) DeleteObject(info.hbmMask);
            } else result[index]=QCursor(fallbackShapes[index]);
        }
        return result;
    }();
    return cursors.at(direction);
#else
    return QCursor(fallbackShapes.at(direction));
#endif
}
