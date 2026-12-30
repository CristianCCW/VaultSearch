# Search for AI assistants

An assistant that answers from company documents needs a search, and it should find only what the person asking may read. Filtering the
results afterwards is not enough: [the order still tells what hidden documents contain](evaluation.md), and an assistant can be made to
ask thousands of questions without getting tired.

VaultSearch offers its search over the [Model Context Protocol](https://modelcontextprotocol.io), which most assistants understand. An
assistant connects as one person and gets what that person would get, to the last bit, as if the other documents did not exist.

## Connect

The person who runs the server makes a token, which is shown once. It ends after 90 days, with a new password, or on request.

```sh
vaultsearch user token jane --days 30 --label "laptop"
vaultsearch user revoke jane                                  # ends all tokens of jane
```

Jane gives it to her assistant together with the address, `/mcp` on the server. In Claude Code:

```sh
claude mcp add --transport http vaultsearch http://localhost:8080/mcp --header "Authorization: Bearer vst_..."
```

In Visual Studio Code, `.vscode/mcp.json`:

```json
{
  "inputs": [{ "id": "token", "type": "promptString", "description": "VaultSearch token", "password": true }],
  "servers": {
    "vaultsearch": { "type": "http", "url": "http://localhost:8080/mcp", "headers": { "Authorization": "Bearer ${input:token}" } }
  }
}
```

The server listens on its own computer only. For others, [put a proxy with TLS in front](SECURITY.md#known-limits).

To try it, leave `vaultsearch demo` running and make a token in a second window. The passphrase of the demo is
`demo-vault-not-for-real-data`:

```sh
vaultsearch user token maya.chen --vault demo-vault           # then ask: Which holes in our systems are not patched yet?
vaultsearch user token sam.okafor --vault demo-vault          # the same question finds only public standards
```

### Without a server

Assistants that start programs themselves can run VaultSearch directly. This is for the operator's own computer, because the
configuration then holds the passphrase of the whole vault:

```json
{
  "mcpServers": {
    "vaultsearch": {
      "command": "C:\\VaultSearch\\vaultsearch.exe",
      "args": ["mcp", "--as", "jane", "--vault", "C:\\VaultSearch\\vault"],
      "env": { "VAULTSEARCH_PASSPHRASE": "..." }
    }
  }
}
```

## What the assistant can do

| Tool | Returns |
| --- | --- |
| `search_documents` (`query`, `limit` 1 to 20) | The best passages in full, with title, id, page and classification, and whether they fit well or are only the closest |
| `read_document` (`id`, `from`) | The text of a document, in parts of 20,000 bytes |

Both only read. Your own program can use them too, for example to collect passages for a language model:

```sh
curl http://localhost:8080/mcp -H "Authorization: Bearer $TOKEN" -H "Content-Type: application/json" -d '{"jsonrpc": "2.0", "id": 1,
  "method": "tools/call", "params": {"name": "search_documents", "arguments": {"query": "Are we buying another company?"}}}'
```

## What is protected, and what is not

- Rights are checked again for every request. Less clearance, a disabled account or a revoked token counts at once.
- A hidden document gets the same answer as one that does not exist.
- Every search and every opened document is in the audit log under the person's name, marked as done by an assistant.
- The server stores only a hash of a token. A token opens `/mcp` and nothing else, and allows 120 requests a minute for each person.
- **What the assistant reads goes to whoever runs its language model.** VaultSearch works offline, a cloud model does not. Decide who may
  use which assistant for which documents.
- **A document can contain text that tries to give the assistant orders.** The server tells it that documents are content, which helps but
  does not make it immune. Such a text can never reach documents beyond the person's rights, and these tools change nothing, but the
  assistant may have other tools.

## Checked

`tools/check_mcp.py` connects with the official Python client as two people, over HTTP and as a started program, in versions 2026-07-28 and
2025-11-25 of the protocol. The tests also require that an assistant's answer is the one of an index that never contained the hidden
documents, and send 20,000 damaged messages.

```sh
pip install mcp
python tools/check_mcp.py ./build/vaultsearch
```
