# Assembles the browser demo in OUT: index.html (web/shell.html), editor.html (ui/index.html with the
# shim that answers its wt* calls), the scripts and wr.wasm. Every file the pages load carries a
# ?v=<content hash>, so a CDN that keeps static files for a long time still serves the new build.
file(MAKE_DIRECTORY ${OUT})
file(COPY_FILE ${WASM} ${OUT}/wr.wasm)
foreach(f host.js worklet.js editor-shim.js)
  file(COPY_FILE ${SOURCE}/web/${f} ${OUT}/${f})
endforeach()

function(stamp name var)
  file(SHA1 ${OUT}/${name} hash)
  string(SUBSTRING ${hash} 0 10 hash)
  set(${var} ${hash} PARENT_SCOPE)
endfunction()

stamp(editor-shim.js shim)
file(READ ${SOURCE}/ui/index.html editor)
string(REPLACE "<head>\n" "<head>\n<script src=\"editor-shim.js?v=${shim}\"></script>\n" editor "${editor}")
file(WRITE ${OUT}/editor.html "${editor}")

file(READ ${SOURCE}/web/shell.html shell)
foreach(name editor.html host.js worklet.js wr.wasm)
  stamp(${name} hash)
  string(REPLACE "{{${name}}}" "${hash}" shell "${shell}")
endforeach()
string(REPLACE "{{version}}" "${VERSION}" shell "${shell}")
file(WRITE ${OUT}/index.html "${shell}")
