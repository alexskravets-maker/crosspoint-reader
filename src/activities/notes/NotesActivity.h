#pragma once

#include <string>
#include <vector>

#include "activities/UiListActivity.h"
#include "components/OptionPopup.h"

// Plain-text notes in /notes on the SD card. Row 0 creates a note; the other
// rows open a note in the on-screen keyboard. Hold or swipe a note to delete it.
class NotesActivity final : public UiListActivity {
 public:
  NotesActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void render(RenderLock&&) override;

  static constexpr const char* NOTES_DIR = "/notes";
  // Keeps the editor's text and its per-frame line wrapping small.
  static constexpr size_t MAX_NOTE_BYTES = 4000;

 private:
  int listCount() const override { return static_cast<int>(rowItems.size()); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void onRowLongPress(int index) override;
#if FREEINK_CAP_TOUCH
  bool canSwipeDelete(int index) const override { return index > 0 && index < listCount(); }
  void swipeDelete(int index) override;
#endif
  bool handleCustomInput() override;
  bool handleButtons() override;
  const char* headerTitle() const override;

  void reload();
  void rebuildRowItems();
  void openEditor(int index);
  void saveNote(const std::string& fileName, const std::string& text);
  void showNoteActions();
  void showDeleteConfirmation();
  void deleteSelectedNote();
  std::string noteFileName(int index) const { return fileNames[index - 1]; }
  static std::string notePath(const std::string& fileName);
  static std::string newNoteFileName();

  // File names (without directory) sorted newest name first, plus a one-line
  // preview of each, both read when the list reloads rather than per repaint.
  std::vector<std::string> fileNames;
  std::vector<std::string> previews;
  std::vector<freeink::ui::ListItem> rowItems;
  OptionPopup popup;
  bool confirmingDelete = false;
};
