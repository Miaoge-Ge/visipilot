#include "core/examples.h"

#include <fstream>
#include <system_error>

namespace visipilot
{
namespace
{

const std::vector<ExampleScript> kExamples{
    {"hello", "Hello VisiPilot", "Minimal script: print and a commented click.", "hello.py"},
    {"login", "Login flow", "Wait for a form, fill it and submit.", "login.py"},
    {"capture", "Capture screenshot", "Save the desktop to screenshot.png.", "capture.py"},
    {"find_all", "Find all matches", "Iterate every match of an icon.", "find_all.py"},
    {"drag_drop", "Drag and drop", "Drag from one point to another.", "drag_drop.py"},
};

const ExampleScript* find_example(std::string_view id)
{
  for (const ExampleScript& item : kExamples)
  {
    if (item.id == id)
    {
      return &item;
    }
  }
  return nullptr;
}

std::string source_for(std::string_view id)
{
  if (id == "hello")
  {
    return "# Hello VisiPilot\n"
           "print(\"Hello from VisiPilot\")\n"
           "\n"
           "# Put button.png next to this script, then uncomment:\n"
           "# click(\"button.png\")\n";
  }
  if (id == "login")
  {
    return "# Login flow: replace the image names with your own screenshots.\n"
           "wait(\"username.png\", 10)\n"
           "click(\"username.png\", hold_ms=40)\n"
           "type(\"demo@example.com\")\n"
           "click(\"password.png\")\n"
           "type(\"secret\")\n"
           "click(\"login_button.png\", post_click_ms=200)\n"
           "wait(\"dashboard.png\", 15)\n";
  }
  if (id == "capture")
  {
    return "# Save a desktop screenshot next to this script.\n"
           "capture(\"screenshot.png\")\n"
           "print(\"saved screenshot.png\")\n";
  }
  if (id == "find_all")
  {
    return "# Every match of icon.png, sorted by score.\n"
           "for match in find_all(\"icon.png\"):\n"
           "    print(match.score, match.rect)\n";
  }
  if (id == "drag_drop")
  {
    return "# Drag from (100, 200) to (500, 200).\n"
           "drag_drop(100, 200, 500, 200, hold_ms=60)\n"
           "print(\"drag complete\")\n";
  }
  return {};
}

Result<void> write_text(const std::filesystem::path& path, const std::string& text)
{
  std::ofstream stream(path, std::ios::binary | std::ios::trunc);
  if (!stream)
  {
    return Error{ErrorCode::PermissionDenied, "cannot write " + path.string()};
  }
  stream.write(text.data(), static_cast<std::streamsize>(text.size()));
  if (!stream)
  {
    return Error{ErrorCode::PermissionDenied, "failed while writing " + path.string()};
  }
  return {};
}

} // namespace

const std::vector<ExampleScript>& example_scripts()
{
  return kExamples;
}

std::string example_source(std::string_view id)
{
  return source_for(id);
}

Result<void> write_example(const std::filesystem::path& directory, std::string_view id)
{
  const ExampleScript* item = find_example(id);
  if (item == nullptr)
  {
    return Error{ErrorCode::InvalidArgument, "unknown example '" + std::string{id} + "'"};
  }
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  if (error)
  {
    return Error{ErrorCode::PermissionDenied, error.message()};
  }
  return write_text(directory / item->filename, source_for(id));
}

Result<std::vector<std::filesystem::path>> write_all_examples(
    const std::filesystem::path& directory)
{
  std::vector<std::filesystem::path> written;
  for (const ExampleScript& item : kExamples)
  {
    Result<void> result = write_example(directory, item.id);
    if (!result)
    {
      return result.error();
    }
    written.push_back(directory / item.filename);
  }
  return written;
}

} // namespace visipilot
