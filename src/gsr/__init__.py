"""GameSourceRecover (gsr) - recover readable source and assets from game builds.

A reverse-engineering / preservation toolkit. It detects the technology a game
build was made with and applies the appropriate recovery path:

* Godot   -> native .pck reader (formats 1-4, embedded packs), script detection
* Unity   -> Mono assembly recovery, IL2CPP metadata, AssetBundle (UnityFS) reader
* .NET    -> PE / CLI metadata reader (types, methods, fields)
* Java    -> .class / .jar parser with bytecode disassembly
* Python  -> .pyc parser, PyInstaller archive reader
* Lua     -> bytecode header detection
* generic -> archive extraction and plain-source collection

Recovered output is a *reconstruction*, not the original project. See NOTICE.md.
"""

__version__ = "1.0.0"
APP_NAME = "GameSourceRecover"
APP_AUTHOR = "GameSourceRecover contributors"
