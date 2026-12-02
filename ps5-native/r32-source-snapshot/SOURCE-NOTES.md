# Clan Bomber 1.2 source materials

This source set accompanies the r32 game executable SHA-256
`278db64b937c6b34b9848a38999de37a3a649037aa53911134a00922b50dc4b6`.
The game directory contains the r32 game source snapshot, including the
prior map-selection update and the installed red fedora sprite. The platform
directory and `ps5_main.cpp` contain the platform sources; the SDL Vulkan
overlay contains renderer sources. `link.rsp` records the actual local link
inputs. `link-object-inventory.json` hashes the object inputs and the adjacent
`link-objects` folder retains the 59 game and CRT objects for relinking work.
The local absolute paths in the response file require adjustment on another
machine; a clean rebuild and relink have not been demonstrated.

`prior-source` contains the previously retained SDL, SDK, PSXS5, Mesa and
game source materials and their provenance notes. `recipe-sources` contains
upstream archives for bzip2 1.0.8, FreeType 2.13.2, libiconv 1.17,
libpng 1.6.43, libsamplerate 0.2.2, libwebp 1.4.0, zlib 1.3.2 and openlibm
0.8.6; each matches the SHA-256 in the retained PacBrew source recipe. The
recipe version and hash are evidence of the prescribed source; they do not
prove the exact installed static archive was rebuilt from it. The SDK recipe
uses LLVM 18.1.8 for libc++, libc++abi and libunwind. Character-art contains
the original generated sheets before game-grid assembly.

Earlier notes identify unresolved exact build correspondence for some linked
archives and for the companion module generator's actual manifest inputs.
Those limitations remain; do not represent this set as a verified clean
rebuild or complete proof of source-to-binary correspondence. Original
licenses and applicable notices are supplied in the app folder.
