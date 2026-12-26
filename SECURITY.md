# Security

## Supported version

Only the [newest release](https://github.com/MattFor/lexiglance/releases/latest) gets security fixes. Each fix goes out as a new version. Test with that version before a report.

## Report a vulnerability

Use the [private report form](https://github.com/MattFor/lexiglance/security/advisories/new) of this repository. Do not open a public issue. Name the version, the operating system and the steps that show the fault. A small file or program that shows it helps most.

## Scope

- **In scope:** the daemon, the settings app, `lexiglancectl`, the installers and packages, the update from inside the app, and the workflows that build a release. Files and servers that Lexiglance reads count too: dictionaries, themes, language files, audio sources and downloads.
- **Not in scope:** faults that need control of the user account or administrator rights first, and faults in Qt, ONNX Runtime, Tesseract or another library, unless Lexiglance uses the library in an unsafe way.
