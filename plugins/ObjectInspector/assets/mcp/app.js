// The session token rides in the URL fragment, which browsers never send to the
// server, so this page reads it locally and puts it into the header the MCP
// client must send. Nothing here is persisted.
const token = new URLSearchParams(location.hash.slice(1)).get("token") || "";
if (token) history.replaceState(null, "", location.pathname + location.search);
const base = location.origin + location.pathname.replace(/\/$/, "");
const endpoint = base + "/api/mcp";
const i18nEndpoint = base + "/api/i18n";

const config = {
  mcpServers: {
    "cabbird-object-inspector": {
      type: "http",
      url: endpoint,
      headers: token ? { "X-Cabbird-Token": token } : {}
    }
  }
};
const text = JSON.stringify(config, null, 2);

// English fallback only; localized strings are served from the plugin's
// cabbird.localization catalog via GET /api/i18n.
const t = {
  locale: "en",
  title: "Object Inspector MCP",
  copy: "Copy configuration",
  copied: "Copied",
  failed: "Copy failed",
  noToken: "Session token missing; reopen this page from Object Inspector"
};

const heading = document.getElementById("heading");
const endpointLabel = document.getElementById("endpoint");
const configBlock = document.getElementById("config");
const copyButton = document.getElementById("copy");

function applyStrings() {
  document.documentElement.lang = t.locale || "en";
  document.title = t.title;
  if (heading) heading.textContent = t.title;
  endpointLabel.textContent = token ? endpoint : `${endpoint} (${t.noToken})`;
  copyButton.textContent = t.copy;
}

applyStrings();
configBlock.textContent = text;
if (!token) {
  copyButton.disabled = true;
} else {
  fetch(i18nEndpoint, { headers: { "X-Cabbird-Token": token } })
    .then((res) => (res.ok ? res.json() : null))
    .then((data) => {
      if (!data || typeof data !== "object") return;
      for (const key of ["locale", "title", "copy", "copied", "failed", "noToken"]) {
        if (typeof data[key] === "string" && data[key].length > 0) t[key] = data[key];
      }
      applyStrings();
    })
    .catch(() => {});
}

copyButton.addEventListener("click", async () => {
  try {
    await navigator.clipboard.writeText(text);
  } catch {
    const area = document.createElement("textarea");
    area.value = text;
    document.body.appendChild(area);
    area.select();
    const copied = document.execCommand("copy");
    area.remove();
    if (!copied) {
      copyButton.textContent = t.failed;
      return;
    }
  }
  copyButton.textContent = t.copied;
  setTimeout(() => { copyButton.textContent = t.copy; }, 1500);
});
