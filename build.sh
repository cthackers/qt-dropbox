cmake -S qt-dropbox -B qt-dropbox-build -DCMAKE_BUILD_TYPE=Release
cmake --build qt-dropbox-build
cp qt-dropbox-build/qt-dropbox ~/.local/bin/qt-dropbox
