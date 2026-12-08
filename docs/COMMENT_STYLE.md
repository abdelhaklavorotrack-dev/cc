# Comment style

Comments are for the next engineer reading the code. They explain what the code cannot say by itself.

## Write
- **Why**, not what: the constraint, invariant, trade-off or bug that forced this shape.
  `// Stable input order: ReSTIR reservoirs store light indices across frames.`
- **Units and spaces** where they are not obvious: metres, radians, linear vs sRGB, world vs view space.
- **Links** to the ADR, issue or paper a non-obvious algorithm comes from.
- **Numbers with a source**: a measured cost names the scene, build type and GPU, or is labelled a target.

## Do not write
- Restatements of the code (`// increment i`).
- Promotional wording: *AAA, MegaLights, next-gen, world-class, cutting-edge, state-of-the-art, blazing,
  effortless, revolutionary, ultimate*. Describe the technique instead (e.g. "clustered stochastic light
  sampling").
- Exclamation marks.
- Performance claims without a measurement ("0.00 ms overhead", "scales effortlessly to 1024+ lights").
- Commented-out code; history lives in git.

## Enforcement
`tools/check_comment_style.sh` runs in CI on the lines a pull request **adds** to C++/Slang files. Existing comments
are fixed when the surrounding code is touched, not in a mass rewrite.

Run it locally against your base branch:

```sh
tools/check_comment_style.sh origin/<base-branch>
```
