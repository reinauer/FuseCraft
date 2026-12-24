// SPDX-License-Identifier: BSD-2-Clause
import { createRoot } from 'react-dom/client';
import '@fontsource-variable/inter';
import '@fontsource-variable/jetbrains-mono';
import App from './App';
import { createLocalBackend } from './local_backend';
import './style.css';
const root = createRoot(document.getElementById('root')!);
if (__FUSECRAFT_BROWSER__) {
  const { default: BrowserApp } = await import('./BrowserApp');
  root.render(<BrowserApp />);
} else {
  const backend = createLocalBackend(__FUSECRAFT_VERSION__, {
    url: new URL(location.href),
    fetch: window.fetch.bind(window),
    storage: {
      getItem: (key) => sessionStorage.getItem(key),
      setItem: (key, value) => sessionStorage.setItem(key, value),
    },
    replaceUrl: (url) => history.replaceState(null, '', url),
  });
  root.render(<App backend={backend} />);
}
