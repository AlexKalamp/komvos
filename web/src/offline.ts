// Works offline after the first visit, and offers new versions. The service
// worker itself is offline/service-worker.js.

const CHECK_EVERY = 60 * 60 * 1000; // milliseconds

export interface Offline {
  /** The whole site is saved on this device. */
  ready(): void;
  /** A newer version than this page can be loaded. Call load to do so. */
  update(load: () => void): void;
}

export async function startOffline(tell: Offline): Promise<void> {
  // While developing, files change all the time and must not be kept.
  if (!import.meta.env.PROD || !("serviceWorker" in navigator)) return;
  const workers = navigator.serviceWorker;

  let registration: ServiceWorkerRegistration;
  let controlled = workers.controller !== null;
  let loading = false;
  const load = () => {
    loading = true;
    // Once the new version has taken over, the page is loaded again (below).
    if (registration.waiting) registration.waiting.postMessage("activate");
    else location.reload();
  };
  workers.addEventListener("controllerchange", () => {
    if (loading) location.reload();
    // Another tab loaded the new version. This one goes on with the old.
    else if (controlled) tell.update(load);
    controlled = true;
  });

  try {
    registration = await workers.register("./sw.js");
  } catch {
    return; // Private windows and full disks may refuse. The site works, but only online.
  }
  void workers.ready.then(() => tell.ready());
  if (registration.waiting && registration.active) tell.update(load);
  registration.addEventListener("updatefound", () => {
    const next = registration.installing;
    next?.addEventListener("statechange", () => {
      if (next.state === "installed" && registration.active) tell.update(load);
    });
  });

  // Browsers look for a new version when a page opens. An installed app can stay
  // open for weeks, so also look when it is used again.
  let checked = Date.now();
  document.addEventListener("visibilitychange", () => {
    if (document.visibilityState !== "visible" || Date.now() - checked < CHECK_EVERY) return;
    checked = Date.now();
    registration.update().catch(() => {}); // no connection
  });
}

/** Chrome and Edge let a page offer to install it. Others only do so in their menus. */
interface InstallPrompt extends Event {
  prompt(): Promise<unknown>;
}

export function offerInstall(button: HTMLButtonElement): void {
  let offer: InstallPrompt | undefined;
  const show = (event?: Event) => {
    offer = event as InstallPrompt | undefined;
    button.hidden = !offer;
  };
  window.addEventListener("beforeinstallprompt", (event) => {
    event.preventDefault(); // no banner: the button is enough
    show(event);
  });
  window.addEventListener("appinstalled", () => show());
  button.addEventListener("click", async () => {
    await offer?.prompt();
    show(); // an offer can be used once
  });
}
