# DualPane to-do list

Ideas that are planned but not built yet, in the suggested order.

## 3.7: Terminal, checksums and comparing files

- [ ] **Open in Terminal.** Ctrl+` and a menu item open the active pane's
      folder in Windows Terminal, PowerShell, Command Prompt or Git Bash
      (only the ones installed are listed).
  - [ ] An "as administrator" choice, through Windows' usual UAC prompt.
  - [ ] Remember which one Ctrl+` opens.
- [ ] **Checksums.** Copy SHA-256 from the right-click menu, and Verify
      checksum, which compares a file with a pasted value. Uses Windows'
      BCrypt, with progress and Cancel for large files.
- [ ] **Compare two files.** One selected in each pane, or two in the same
      pane. Different sizes answer at once; otherwise the bytes are compared
      directly, stopping at the first difference.
- [ ] **Compare by content in Sync.** Uses the same comparison, for files
      whose name, size and date match.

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
