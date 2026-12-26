// Frees a buffer now. Browsers put off cleaning up, most of all while a worker runs without a pause, and a check reads the
// whole dump in one go: without this, Chromium held 1.6 GB of slices it had no more use for. Whatever is sent to a port
// whose other end is closed is dropped at once.
function discard(buffer) {
  if (!discard.port) {
    const { port1, port2 } = new MessageChannel();
    port2.close();
    discard.port = port1;
  }
  if (buffer.byteLength) discard.port.postMessage(buffer, [buffer]);
}
