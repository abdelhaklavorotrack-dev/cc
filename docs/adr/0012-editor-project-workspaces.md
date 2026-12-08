# ADR 0012: Editor project workspaces

- **Status:** Accepted
- **Date:** 2026-11-22

## Context

NOVA Craft previously started directly in a sample scene and treated scene JSON files as the main entry point. That made project ownership, asset portability, and safe switching between scenes unclear. The editor needs a project-first entry screen, a predictable on-disk layout, and an explicit decision before discarding edits.

## Decision

Interactive desktop launches without a scene-selection command open the project hub. The hub offers:

- a new empty project;
- a new project initialized from the village scene;
- opening an existing project;
- importing an older `.nova.json` scene into a new project;
- recent projects and a way to resume the current project.

Each project occupies its own directory:

```text
<Project>/
  <Project>.nova-project.json
  Scenes/
    Main.nova.json
  Assets/
```

The manifest names `Scenes/Main.nova.json` as the startup scene. New projects default to an empty scene; the village is an optional template. Models imported into a project are copied into `Assets/`. A glTF file is packaged with sibling files so its relative buffer and texture references remain valid. Scene references inside a project are stored as project-relative paths.

Legacy import reads the selected scene without modifying it, creates a new project, copies available external models into `Assets/`, and saves the converted scene as `Scenes/Main.nova.json` after asynchronous imports complete.

A compact File menu provides project creation/opening, Save, Save As, old-scene import, project home, and exit. The project name and an asterisk indicate unsaved scene edits. Before replacing the current scene/project or exiting with edits, NOVA Craft offers **Save**, **Don't Save**, and **Cancel**. Save As inside a project updates its startup-scene reference; destinations outside the project are rejected.

The editor stores up to eight recent manifest paths in the user's application configuration directory. Recent paths are local to the current user and are not written into the project.

## Consequences

- Projects can be moved as a directory without relying on the original location of imported models.
- Existing `.nova.json` files remain readable and are not overwritten by conversion.
- Project creation refuses to reuse a non-empty destination directory.
- Opening model assets is asynchronous; the editor displays a loading state while the startup scene's models are restored.
- Recent-project paths are machine-local; they do not travel with the project.
- The scene JSON writer uses version 3 while the loader continues to accept older scene files.

## Alternatives considered

- **Continue opening the sample scene by default:** rejected because it hides the project lifecycle and encourages editing an unnamed scene.
- **Store project state in a global engine database:** rejected because it makes projects harder to copy and share.
- **Move or rewrite the old scene during import:** rejected to preserve the original file and provide a safe migration path.
