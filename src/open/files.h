// Files as the panel is told of them: read from a directory, with a name, a time and a picture to show, and
// written where the panel reads them (shell\live.h). For list.cpp, what is in a directory, and find.cpp, what
// in it and in those inside it has a name that fits.
#pragma once
#include <windows.h>

#include <wincodec.h>

#include <string>
#include <vector>

#include "list.h"

namespace tbf::list {

struct File {
    std::wstring name, path;  // as on disk
    bool directory = false;
    bool elsewhere = false;   // a directory that is really another one: its files are not in here
    unsigned long long when = 0, size = 0;
    std::wstring shown, note, picture;
};

// Adds what is in a directory, but for what is hidden and for downloads still under way. False if it cannot be read.
bool ReadDirectory(const std::wstring& path, std::vector<File>& files);
std::wstring When(unsigned long long when);        // "now", 9:40, Tue
std::wstring ShownName(const std::wstring& path, const std::wstring& name);  // as File Explorer has it
// One name for a picture as long as the file stays as it is.
std::wstring PictureName(const File& file, int pixels);
bool SavePicture(IWICImagingFactory* wic, const std::wstring& path, int pixels, bool own, const std::wstring& to);
bool WritePicture(IWICImagingFactory* wic, IWICBitmapSource* picture, int pixels, const std::wstring& to);
bool There(const std::wstring& path);
// The directory of a live folder: that path, with what stands for something in it filled in, or shell:Downloads and the like.
// Empty if there is no such place.
std::wstring PathOf(const std::wstring& live);
// In one step, so that the panel never sees half of it. `state`: "ok", "unreadable", or "part" of what is being found.
// `manager`: what Windows opens the directory with, if it is not File Explorer.
void WriteList(const std::wstring& to, const wchar_t* state, size_t total, const std::wstring& about, const std::vector<File>& files,
               const std::wstring& manager = std::wstring());

// Tells the panel that there is more to show, or only asks. False: it has moved on.
bool Tell(const Request& request, LPARAM what = 0);

// What a search asks for (Request::find). The panel says what else is typed while this goes on.
void Find(const Request& request, const std::wstring& path, const std::wstring& directory);

}  // namespace tbf::list
