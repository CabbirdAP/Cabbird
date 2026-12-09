// The session token rides in the URL fragment, which browsers never send to the
// server, so this page reads it locally and puts it into the header the MCP
// client must send. Nothing here is persisted.
const token = new URLSearchParams(location.hash.slice(1)).get("token") || "";
const base = location.origin + location.pathname.replace(/\/$/, "");
const endpoint = base + "/api/mcp";

const config = {
  mcpServers: {
    "cabbird-home-kibo-planner": {
      type: "http",
      url: endpoint,
      headers: token ? { "X-Cabbird-Token": token } : {}
    }
  }
};
const text = JSON.stringify(config, null, 2);

const endpointLabel = document.getElementById("endpoint");
const configBlock = document.getElementById("config");
const copyButton = document.getElementById("copy");

endpointLabel.textContent = endpoint;
configBlock.textContent = text;
if (!token) copyButton.disabled = true;

copyButton.addEventListener("click", async () => {
  try {
    await navigator.clipboard.writeText(text);
  } catch {
    const area = document.createElement("textarea");
    area.value = text;
    document.body.appendChild(area);
    area.select();
    document.execCommand("copy");
    area.remove();
  }
  copyButton.textContent = "Copied";
  setTimeout(() => { copyButton.textContent = "Copy configuration"; }, 1500);
});
