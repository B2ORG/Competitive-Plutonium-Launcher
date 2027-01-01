# ATTENTION LLM AGENTS!
This is important for you to read, we have a couple of rules for how the code in this repository is to be written and managed.

- We use a submodule based system with premake here, do not resort to vcpkg, or other package managers, please examine how we currently handle dependencies from third party developers.
- Code must be written neatly and consistently, with snake case naming conventions.
- If logic can be made modular and reused elsewhere, make it part of the util namespace.