#include "NotesActivity.h"

#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <strings.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "MappedInputManager.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "fontIds.h"

namespace fui = freeink::ui;

namespace {
constexpr int ENTER_ACTIONS_MODE_MS = 700;
constexpr size_t PREVIEW_BYTES = 80;
constexpr size_t NAME_BUFFER_SIZE = 256;
constexpr const char* TMP_PATH = "/notes/.note.tmp";

bool endsWithTxt(const char* name) {
  const size_t len = strlen(name);
  return len > 4 && strcasecmp(name + len - 4, ".txt") == 0;
}

// Cuts at the first line break and at a UTF-8 boundary within PREVIEW_BYTES.
std::string previewOf(std::string text) {
  const size_t lineEnd = text.find_first_of("\r\n");
  if (lineEnd != std::string::npos) text.resize(lineEnd);
  if (text.size() > PREVIEW_BYTES) {
    size_t cut = PREVIEW_BYTES;
    while (cut > 0 && (static_cast<uint8_t>(text[cut]) & 0xC0) == 0x80) --cut;
    text.resize(cut);
    text += "...";
  }
  return text;
}
}  // namespace

NotesActivity::NotesActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("Notes", renderer, mappedInput, /*wantsTouchLongPress=*/true) {}

void NotesActivity::onEnter() {
  UiListActivity::onEnter();
  reload();
  nav.selected = 0;
  requestUpdate();
}

const char* NotesActivity::headerTitle() const { return tr(STR_NOTES); }

std::string NotesActivity::notePath(const std::string& fileName) { return std::string(NOTES_DIR) + "/" + fileName; }

std::string NotesActivity::newNoteFileName() {
  char base[48];
  struct tm local = {};
  if (halClock.localTime(local) && local.tm_year >= 120) {
    strftime(base, sizeof(base), "%Y-%m-%d %H-%M", &local);
  } else {
    snprintf(base, sizeof(base), "Note");
  }
  for (int n = 1; n < 1000; ++n) {
    char name[64];
    if (n == 1 && base[0] != 'N') {
      snprintf(name, sizeof(name), "%s.txt", base);
    } else {
      snprintf(name, sizeof(name), "%s %d.txt", base, n);
    }
    if (!Storage.exists(notePath(name).c_str())) return name;
  }
  return std::string(base) + " new.txt";
}

void NotesActivity::reload() {
  fileNames.clear();
  previews.clear();

  HalFile dir = Storage.open(NOTES_DIR);
  if (dir && dir.isDirectory()) {
    char name[NAME_BUFFER_SIZE];
    for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
      file.getName(name, sizeof(name));
      if (name[0] == '.' || file.isDirectory() || !endsWithTxt(name)) continue;
      fileNames.emplace_back(name);
    }
    dir.close();
  }
  // Dated names sort newest first.
  std::sort(fileNames.begin(), fileNames.end(), [](const std::string& a, const std::string& b) { return a > b; });

  previews.reserve(fileNames.size());
  for (const auto& fileName : fileNames) {
    std::string head;
    HalFile file;
    if (Storage.openFileForRead("NOTES", notePath(fileName), file)) {
      char buffer[PREVIEW_BYTES + 1];
      const int read = file.read(buffer, PREVIEW_BYTES + 1);
      if (read > 0) head.assign(buffer, static_cast<size_t>(read));
      file.close();
    }
    head = previewOf(std::move(head));
    previews.push_back(head.empty() ? std::string(tr(STR_EMPTY_NOTE)) : std::move(head));
  }
  rebuildRowItems();
}

void NotesActivity::rebuildRowItems() {
  rowItems.clear();
  rowItems.reserve(fileNames.size() + 1);

  fui::ListItem add;
  add.label = tr(STR_NEW_NOTE);
  add.actionValue = 0;
  rowItems.push_back(add);

  for (size_t i = 0; i < fileNames.size(); ++i) {
    fui::ListItem item;
    item.label = previews[i].c_str();
    item.subtitle = fileNames[i].c_str();
    item.icon = listIconFor(UIIcon::Text, 32);
    item.actionValue = static_cast<int16_t>(i + 1);
    rowItems.push_back(item);
  }
}

void NotesActivity::activateIndex(const int index) {
  if (popup.isActive()) return;
  if (index < 0 || index >= listCount()) return;
  app.clearTapFlash();
  nav.selected = index;
  openEditor(index);
}

void NotesActivity::onRowLongPress(const int index) {
  if (popup.isActive()) return;
  if (index <= 0 || index >= listCount()) return;
  app.clearTapFlash();
  nav.selected = index;
  showNoteActions();
}

bool NotesActivity::handleCustomInput() {
  if (popup.handleInput(mappedInput, [this] { requestUpdate(); })) return true;
  if (confirmingDelete) {
    // Popup dismissed without a choice.
    confirmingDelete = false;
    requestUpdate();
    return true;
  }
  return false;
}

bool NotesActivity::handleButtons() {
  if (mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, ENTER_ACTIONS_MODE_MS)) {
    if (nav.selected > 0) showNoteActions();
    return true;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return true;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    openEditor(nav.selected);
    return true;
  }
  return false;
}

void NotesActivity::openEditor(const int index) {
  if (index < 0 || index >= listCount()) return;

  std::string fileName;
  std::string text;
  if (index > 0) {
    fileName = noteFileName(index);
    // An empty file reads as failure; it simply opens empty.
    if (!Storage.readFileToString("NOTES", notePath(fileName), MAX_NOTE_BYTES, text)) text.clear();
  }

  const std::string title = index > 0 ? fileName.substr(0, fileName.size() - 4) : std::string(tr(STR_NEW_NOTE));
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, title, std::move(text),
                                                           MAX_NOTE_BYTES, InputType::Multiline);
  if (!keyboard) {
    LOG_ERR("NOTES", "OOM: note editor");
    return;
  }
  startActivityForResult(std::move(keyboard), [this, fileName](const ActivityResult& result) {
    if (result.isCancelled) return;
    const auto& typed = std::get<KeyboardResult>(result.data).text;
    // A new note left empty is not worth a file.
    if (fileName.empty() && typed.empty()) return;
    const std::string savedName = fileName.empty() ? newNoteFileName() : fileName;
    saveNote(savedName, typed);
    reload();
    nav.selected = 0;
    for (size_t i = 0; i < fileNames.size(); ++i) {
      if (fileNames[i] == savedName) nav.selected = static_cast<int>(i + 1);
    }
    nav.follow(listCount());
    requestUpdate();
  });
}

void NotesActivity::saveNote(const std::string& fileName, const std::string& text) {
  if (!Storage.ensureDirectoryExists(NOTES_DIR)) {
    LOG_ERR("NOTES", "Cannot create %s", NOTES_DIR);
    return;
  }
  HalFile file;
  if (!Storage.openFileForWrite("NOTES", TMP_PATH, file)) return;
  const size_t written = file.write(text.data(), text.size());
  file.close();
  if (written != text.size()) {
    LOG_ERR("NOTES", "Short write for %s", fileName.c_str());
    Storage.remove(TMP_PATH);
    return;
  }
  if (!Storage.replaceFile(TMP_PATH, notePath(fileName).c_str())) {
    LOG_ERR("NOTES", "Cannot save %s", fileName.c_str());
  }
}

void NotesActivity::showNoteActions() {
  if (popup.isActive() || nav.selected <= 0 || nav.selected >= listCount()) return;
  const StrId options[] = {StrId::STR_OPEN, StrId::STR_DELETE};
  popup.show(StrId::STR_NOTES, options, 2, 0, [this](const int idx) {
    if (idx == 0) {
      openEditor(nav.selected);
    } else if (idx == 1) {
      showDeleteConfirmation();
    }
  });
  requestUpdate();
}

void NotesActivity::showDeleteConfirmation() {
  if (popup.isActive() || nav.selected <= 0 || nav.selected >= listCount()) return;
  confirmingDelete = true;
  const char* options[] = {tr(STR_CANCEL), tr(STR_DELETE)};
  popup.show(tr(STR_DELETE_NOTE_CONFIRM), options, 2, 0, [this](const int idx) {
    confirmingDelete = false;
    if (idx == 1) deleteSelectedNote();
    requestUpdate();
  });
  requestUpdate();
}

#if FREEINK_CAP_TOUCH
void NotesActivity::swipeDelete(const int index) {
  nav.selected = index;
  showDeleteConfirmation();
}
#endif

void NotesActivity::deleteSelectedNote() {
  if (nav.selected <= 0 || nav.selected >= listCount()) return;
  if (!Storage.remove(notePath(noteFileName(nav.selected)).c_str())) {
    LOG_ERR("NOTES", "Cannot delete note");
  }
  reload();
  nav.selected = std::min(nav.selected.load(), listCount() - 1);
  nav.follow(listCount());
  requestUpdate(true);
}

void NotesActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  screen.setContentMarginFromScreen(
      fui::Insets{static_cast<int16_t>(safe.y + metrics.topPadding + metrics.headerHeight),
                  static_cast<int16_t>(renderer.getScreenWidth() - (safe.x + safe.width)),
                  static_cast<int16_t>(renderer.getScreenHeight() - (safe.y + safe.height) + metrics.buttonHintsHeight),
                  static_cast<int16_t>(safe.x)});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  // This hint names a physical button, so omit it on touch boards.
  if (!mappedInput.hasTouch() && !fileNames.empty()) {
    const int helpLineHeight = renderer.getLineHeight(SMALL_FONT_ID);
    const fui::Rect band = screen.takeBottom(static_cast<int16_t>(helpLineHeight + metrics.verticalSpacing));
    GUI.drawHelpText(renderer, Rect{band.x, band.y + metrics.verticalSpacing, band.width, helpLineHeight},
                     tr(STR_HOLD_OPEN_FOR_ACTIONS));
  }

  fui::ListProps props;
  props.items = rowItems.data();
  props.count = static_cast<uint16_t>(rowItems.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch | fui::InputLongPress;
  syncListViewport(screen, props);
#if FREEINK_CAP_TOUCH
  configureSwipeDelete(screen, props);
#endif
  screen.list(props);
}

void NotesActivity::render(RenderLock&& lock) {
  if (popup.processRender(renderer, mappedInput)) return;
  UiListActivity::render(std::move(lock));
}
