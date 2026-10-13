// Loaded at the top of the browser demo's copy of ui/index.html (the plugin's editor, unchanged).
// Defines the wt* functions the plugin binds natively, answered by the demo page around this frame
// (web/host.js, window.parent.wrHost). Results go back as JSON text, parsed by the editor itself.
(function () {
  'use strict';
  var host = window.parent && window.parent !== window ? window.parent : null;
  function ask(name) {
    var args = Array.prototype.slice.call(arguments, 1);
    if (!host || !host.wrHostReady) return Promise.resolve(null);
    return host.wrHostReady.then(function (h) { return h.call(name, args); });
  }
  ['wrGetParams', 'wrBeginEdit', 'wrSetParam', 'wrEndEdit', 'wrPoll', 'wrGetPresets', 'wrLoadPreset', 'wrInitPreset',
    'wrSavePreset', 'wrSetMacroName', 'wrGetInfo', 'wrNoteOn', 'wrNoteOff', 'wrAllNotesOff'].forEach(function (name) {
    window[name] = function () { return ask.apply(null, [name].concat(Array.prototype.slice.call(arguments))); };
  });
  // The page around this frame plays the computer keyboard and starts audio on the first gesture
  // (browsers only allow sound after one), wherever the visitor clicks or types.
  function forward(e, down) { if (host && host.wrHostKey) host.wrHostKey(e, down, document); }
  window.addEventListener('keydown', function (e) { forward(e, true); }, true);
  window.addEventListener('keyup', function (e) { forward(e, false); }, true);
  window.addEventListener('pointerdown', function () { if (host && host.wrHostGesture) host.wrHostGesture(); }, true);
  window.addEventListener('blur', function () { if (host && host.wrHostBlur) host.wrHostBlur(); });
  // a .wrpreset dropped on the editor loads, instead of the browser opening the file
  window.addEventListener('dragover', function (e) { e.preventDefault(); });
  window.addEventListener('drop', function (e) {
    e.preventDefault();
    if (host && host.wrHostDrop && e.dataTransfer) host.wrHostDrop(e.dataTransfer.files);
  });
})();
