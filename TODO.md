# DualPane to-do list

Ideas that are planned but not built yet, in the suggested order.

## 3.8: What's using this file?

- [ ] Show which programs have a file open (Windows' Restart Manager), and
      offer to close them.
  - [ ] Ask programs to close normally first, and warn about unsaved work.
        Never close Windows' own critical processes.
  - [ ] Let go of the file first if DualPane's own preview pane has it open.
  - [ ] Restart Manager works on files, not folders. For a folder, check the
        files inside it, up to a limit.
  - [ ] Offer it when a move, rename or delete fails, if that's possible.

## 3.9: Duplicate finder

- [ ] Find identical files in the current folder or both panes: by size, then
      a partial hash, then a full hash.
  - [ ] Send the chosen copies to the Recycle Bin, never delete them outright.
  - [ ] Always keep at least one copy of each file.
  - [ ] Skip online-only cloud files (checking them would download them), and
        don't count hard links to the same file as duplicates.
  - [ ] Warn when a drive has no Recycle Bin (network and some USB drives).

## Later

- [ ] **Folder sizes** on request.
