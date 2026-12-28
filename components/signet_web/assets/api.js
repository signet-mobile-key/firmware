(function () {
  "use strict";

  const state = {
    spec: null,
    operations: [],
    selectedKey: null,
    current: null,
    requestUi: null,
    lastObjectUrl: null,
  };

  const sidebarEl = document.getElementById("api-sidebar");
  const mainEl = document.getElementById("api-main");
  const errorEl = document.getElementById("api-error");
  const operationEl = document.getElementById("api-operation");
  const guideEl = document.getElementById("api-guide");
  const baseEl = document.getElementById("api-base");

  function createEl(tag, className, text) {
    const node = document.createElement(tag);
    if (className) {
      node.className = className;
    }
    if (text !== undefined && text !== null) {
      node.textContent = String(text);
    }
    return node;
  }

  function clearEl(node) {
    while (node.firstChild) {
      node.removeChild(node.firstChild);
    }
  }

  function appendTextWithLinks(parent, text) {
    const value = String(text);
    const pattern = /OpenAPI reference/gi;
    let cursor = 0;
    let match = pattern.exec(value);
    while (match !== null) {
      if (match.index > cursor) {
        parent.appendChild(document.createTextNode(value.slice(cursor, match.index)));
      }
      const link = document.createElement("a");
      link.setAttribute("href", "/api/openapi.json");
      link.textContent = match[0];
      parent.appendChild(link);
      cursor = match.index + match[0].length;
      match = pattern.exec(value);
    }
    if (cursor < value.length) {
      parent.appendChild(document.createTextNode(value.slice(cursor)));
    }
  }

  function methodSlug(method) {
    const lower = String(method).toLowerCase();
    if (lower === "get" || lower === "post" || lower === "put" || lower === "delete") {
      return lower;
    }
    return "other";
  }

  function safeSameOriginURL(candidate) {
    if (typeof candidate !== "string") {
      throw new Error("Request URL must be a string");
    }
    if (!candidate.startsWith("/api") || (candidate !== "/api" && !candidate.startsWith("/api/"))) {
      throw new Error("Request URL must start with /api");
    }
    const url = new URL(candidate, window.location.origin);
    if (url.origin !== window.location.origin) {
      throw new Error("Refusing to use a cross-origin request URL");
    }
    if (url.pathname !== "/api" && !url.pathname.startsWith("/api/")) {
      throw new Error("Refusing to leave the /api path namespace");
    }
    return url;
  }

  function shellQuote(value) {
    const text = String(value);
    return "'" + text.replace(/'/g, "'\\''") + "'";
  }

  function resolveLocalRef(spec, node) {
    let current = node;
    let guard = 0;
    while (
      current &&
      typeof current === "object" &&
      typeof current.$ref === "string" &&
      guard < 20
    ) {
      const ref = current.$ref;
      if (!ref.startsWith("#/")) {
        break;
      }
      let target = spec;
      const parts = ref.slice(2).split("/");
      for (let index = 0; index < parts.length; index += 1) {
        const part = parts[index].replace(/~1/g, "/").replace(/~0/g, "~");
        if (target && typeof target === "object" && part in target) {
          target = target[part];
        } else {
          target = undefined;
          break;
        }
      }
      if (!target || typeof target !== "object") {
        break;
      }
      current = target;
      guard += 1;
    }
    return current;
  }

  function schemaTypeLabel(schema) {
    if (!schema || typeof schema !== "object") {
      return "any";
    }
    if (Array.isArray(schema.type)) {
      return schema.type.join(" | ");
    }
    if (typeof schema.type === "string") {
      const parts = [schema.type];
      if (schema.format) {
        parts.push("(" + schema.format + ")");
      }
      return parts.join(" ");
    }
    if (Array.isArray(schema.oneOf)) {
      return "oneOf";
    }
    if (Array.isArray(schema.anyOf)) {
      return "anyOf";
    }
    if (schema.enum) {
      return "enum";
    }
    return "object";
  }

  function appendSchemaDetails(parent, schema) {
    const resolved = resolveLocalRef(state.spec, schema);
    if (!resolved) {
      return;
    }
    const details = document.createElement("details");
    details.className = "schema-details";
    const summary = createEl("summary", "", "Schema details (" + schemaTypeLabel(resolved) + ")");
    details.appendChild(summary);
    const pre = document.createElement("pre");
    try {
      pre.textContent = JSON.stringify(resolved, null, 2);
    } catch (err) {
      pre.textContent = "Schema could not be displayed.";
    }
    details.appendChild(pre);
    parent.appendChild(details);
  }

  function showValidation(ui, message) {
    if (!ui || state.requestUi !== ui || !ui.validationEl) {
      return;
    }
    ui.validationEl.textContent = message;
    ui.validationEl.hidden = false;
  }

  function hideValidation(ui) {
    if (!ui || state.requestUi !== ui || !ui.validationEl) {
      return;
    }
    ui.validationEl.textContent = "";
    ui.validationEl.hidden = true;
  }

  function showLoadError(message) {
    clearEl(errorEl);
    errorEl.hidden = false;
    errorEl.appendChild(
      createEl("p", "", "Unable to load the API specification: " + message)
    );
    const link = createEl("a", "", "Open the raw specification at /api/openapi.json");
    link.setAttribute("href", "/api/openapi.json");
    errorEl.appendChild(link);
    clearEl(sidebarEl);
    sidebarEl.appendChild(createEl("p", "sidebar-empty", "API specification unavailable."));
    operationEl.hidden = true;
    guideEl.hidden = true;
  }

  function collectOperations(spec) {
    const result = [];
    const paths = spec.paths && typeof spec.paths === "object" ? spec.paths : {};
    const methods = ["get", "put", "post", "delete", "options", "head", "patch"];
    Object.keys(paths).forEach(function (path) {
      const item = paths[path];
      if (!item || typeof item !== "object") {
        return;
      }
      methods.forEach(function (method) {
        const operation = item[method];
        if (operation && typeof operation === "object") {
          result.push({
            key: method.toUpperCase() + " " + path,
            method: method.toUpperCase(),
            path: path,
            operation: operation,
          });
        }
      });
    });
    return result;
  }

  function selectGuide() {
    state.selectedKey = "guide";
    updateActiveNav();
    operationEl.hidden = true;
    guideEl.hidden = false;
    renderGuide();
  }

  function selectOperation(operationEntry) {
    state.selectedKey = operationEntry.key;
    updateActiveNav();
    guideEl.hidden = true;
    operationEl.hidden = false;
    renderOperation(operationEntry);
  }

  function updateActiveNav() {
    const items = sidebarEl.querySelectorAll(".nav-item");
    for (let index = 0; index < items.length; index += 1) {
      const item = items[index];
      if (item.getAttribute("data-key") === state.selectedKey) {
        item.classList.add("active");
      } else {
        item.classList.remove("active");
      }
    }
  }

  function renderSidebar() {
    clearEl(sidebarEl);
    sidebarEl.appendChild(createEl("h2", "", "Documentation"));

    const guideButton = createEl("button", "nav-item", "Integration guide");
    guideButton.type = "button";
    guideButton.setAttribute("data-key", "guide");
    guideButton.addEventListener("click", selectGuide);
    sidebarEl.appendChild(guideButton);

    const groups = new Map();
    state.operations.forEach(function (operationEntry) {
      const opTags = operationEntry.operation.tags;
      const tagName =
        Array.isArray(opTags) && opTags.length > 0 ? String(opTags[0]) : "Other";
      if (!groups.has(tagName)) {
        groups.set(tagName, []);
      }
      groups.get(tagName).push(operationEntry);
    });

    const orderedTags = [];
    const specTags = Array.isArray(state.spec.tags) ? state.spec.tags : [];
    specTags.forEach(function (tag) {
      if (tag && typeof tag.name === "string" && !orderedTags.includes(tag.name)) {
        orderedTags.push(tag.name);
      }
    });
    groups.forEach(function (_entries, tagName) {
      if (!orderedTags.includes(tagName)) {
        orderedTags.push(tagName);
      }
    });

    orderedTags.forEach(function (tagName) {
      const entries = groups.get(tagName);
      if (!entries || entries.length === 0) {
        return;
      }
      sidebarEl.appendChild(createEl("h2", "", tagName));
      entries.forEach(function (operationEntry) {
        const button = createEl("button", "nav-item");
        button.type = "button";
        button.setAttribute("data-key", operationEntry.key);
        button.appendChild(
          createEl(
            "span",
            "method-badge method-" + methodSlug(operationEntry.method),
            operationEntry.method
          )
        );
        button.appendChild(createEl("span", "nav-path", operationEntry.path));
        button.addEventListener("click", function () {
          selectOperation(operationEntry);
        });
        sidebarEl.appendChild(button);
      });
    });

    updateActiveNav();
  }

  function renderOperation(operationEntry) {
    const operation = operationEntry.operation;
    if (state.requestUi) {
      hideValidation(state.requestUi);
    }
    clearEl(operationEl);

    state.current = operationEntry;
    state.requestUi = {
      queryInputs: [],
      bodyTextarea: null,
      fileInput: null,
      fileInfoEl: null,
      validationEl: null,
      urlEl: null,
      headersEl: null,
      curlEl: null,
      responseEl: null,
      sendButton: null,
    };

    const heading = createEl("div", "op-heading");
    heading.appendChild(
      createEl(
        "span",
        "method-badge method-" + methodSlug(operationEntry.method),
        operationEntry.method
      )
    );
    heading.appendChild(createEl("code", "op-path", operationEntry.path));
    heading.appendChild(createEl("h2", "", operation.summary || operationEntry.path));
    operationEl.appendChild(heading);

    if (operation.description) {
      const description = createEl("p");
      appendTextWithLinks(description, operation.description);
      operationEl.appendChild(description);
    }

    const confirmText = operation["x-signet-confirm"];
    if (confirmText) {
      const confirmNote = createEl("div", "confirm-note");
      confirmNote.appendChild(createEl("strong", "", "Confirmation required. "));
      const confirmSpan = createEl("span");
      appendTextWithLinks(confirmSpan, confirmText);
      confirmNote.appendChild(confirmSpan);
      operationEl.appendChild(confirmNote);
    }

    renderParameters(operation);
    renderRequestBody(operation);
    renderResponses(operation);
    renderPreparedRequest(operationEntry);
    renderResponseSection();

    updateRequestPreview();
  }

  function renderParameters(operation) {
    const section = createEl("section", "section-block");
    section.appendChild(createEl("h3", "", "Parameters"));
    const parameters = Array.isArray(operation.parameters) ? operation.parameters : [];
    if (parameters.length === 0) {
      section.appendChild(createEl("p", "muted", "No parameters."));
      operationEl.appendChild(section);
      return;
    }

    parameters.forEach(function (rawParam, index) {
      const param = resolveLocalRef(state.spec, rawParam);
      if (!param || typeof param !== "object") {
        return;
      }
      const field = createEl("div", "field");
      const schema = resolveLocalRef(state.spec, param.schema);
      const labelText =
        String(param.name) +
        " (" +
        String(param.in) +
        ")" +
        (param.required ? " *" : "");
      const label = createEl("label", "", labelText);
      const inputId = "api-param-" + index;
      label.setAttribute("for", inputId);
      field.appendChild(label);
      const paramMeta = createEl("span", "field-meta");
      appendTextWithLinks(
        paramMeta,
        schemaTypeLabel(schema) + (schema && schema.description ? " - " + schema.description : "")
      );
      field.appendChild(paramMeta);
      if (param.description) {
        const paramDescription = createEl("p", "muted");
        appendTextWithLinks(paramDescription, param.description);
        field.appendChild(paramDescription);
      }

      if (param.in === "query") {
        const input = document.createElement("input");
        input.type = "text";
        input.id = inputId;
        input.name = String(param.name);
        if (schema && schema.type === "integer") {
          input.inputMode = "numeric";
        }
        if (schema && schema.default !== undefined && schema.default !== null) {
          input.value = String(schema.default);
        } else if (param.example !== undefined && param.example !== null) {
          input.value = String(param.example);
        }
        input.addEventListener("input", updateRequestPreview);
        field.appendChild(input);
        state.requestUi.queryInputs.push({ name: String(param.name), input: input });
      } else {
        const meta = createEl("p", "muted", "Provided in the " + String(param.in) + ".");
        field.appendChild(meta);
      }
      section.appendChild(field);
    });

    operationEl.appendChild(section);
  }

  function getRequestBody(operation) {
    if (!operation.requestBody) {
      return null;
    }
    return resolveLocalRef(state.spec, operation.requestBody);
  }

  function formatBytes(size) {
    if (typeof size !== "number" || !isFinite(size)) {
      return "0 bytes";
    }
    if (size >= 1048576) {
      return size + " bytes (" + (size / 1048576).toFixed(2) + " MiB)";
    }
    if (size >= 1024) {
      return size + " bytes (" + (size / 1024).toFixed(1) + " KiB)";
    }
    return size + " bytes";
  }

  function renderRequestBody(operation) {
    const section = createEl("section", "section-block");
    section.appendChild(createEl("h3", "", "Request body"));
    const bodyDef = getRequestBody(operation);

    if (!bodyDef) {
      section.appendChild(createEl("p", "muted", "No request body."));
      const validation = createEl("p", "validation-error", "");
      validation.setAttribute("role", "alert");
      validation.hidden = true;
      state.requestUi.validationEl = validation;
      section.appendChild(validation);
      operationEl.appendChild(section);
      return;
    }

    if (bodyDef.description) {
      const bodyDescription = createEl("p");
      appendTextWithLinks(bodyDescription, bodyDef.description);
      section.appendChild(bodyDescription);
    }
    if (bodyDef.required) {
      section.appendChild(createEl("p", "muted", "This request body is required."));
    }

    const content =
      bodyDef.content && typeof bodyDef.content === "object" ? bodyDef.content : {};
    const contentTypes = Object.keys(content);
    const contentType = contentTypes.length > 0 ? contentTypes[0] : "";
    const media = contentType ? content[contentType] : null;

    section.appendChild(
      createEl("p", "field-meta", "Content type: " + (contentType || "none"))
    );

    if (media && media.schema) {
      appendSchemaDetails(section, media.schema);
    }

    if (contentType === "application/octet-stream") {
      const field = createEl("div", "field");
      const label = createEl("label", "", "Binary file");
      label.setAttribute("for", "api-binary-file");
      field.appendChild(label);
      const fileInput = document.createElement("input");
      fileInput.type = "file";
      fileInput.id = "api-binary-file";
      const fileInfo = createEl("p", "muted", "No file selected.");
      fileInput.addEventListener("change", function () {
        const file =
          fileInput.files && fileInput.files.length > 0 ? fileInput.files[0] : null;
        if (file) {
          fileInfo.textContent = "Selected file: " + file.name + " (" + formatBytes(file.size) + ")";
          hideValidation(state.requestUi);
        } else {
          fileInfo.textContent = "No file selected.";
        }
        updateRequestPreview();
      });
      field.appendChild(fileInput);
      field.appendChild(fileInfo);
      section.appendChild(field);
      state.requestUi.fileInput = fileInput;
      state.requestUi.fileInfoEl = fileInfo;
    } else if (contentType) {
      const field = createEl("div", "field");
      const label = createEl("label", "", "Body editor (" + contentType + ")");
      label.setAttribute("for", "api-body-editor");
      field.appendChild(label);
      const textarea = document.createElement("textarea");
      textarea.id = "api-body-editor";
      textarea.setAttribute("spellcheck", "false");
      let example;
      if (media && media.example !== undefined) {
        example = media.example;
      } else if (media && media.schema) {
        const schema = resolveLocalRef(state.spec, media.schema);
        if (schema && schema.example !== undefined) {
          example = schema.example;
        }
      }
      if (example !== undefined) {
        if (contentType.indexOf("json") !== -1) {
          textarea.value = JSON.stringify(example, null, 2);
        } else {
          textarea.value = String(example);
        }
      }
      textarea.addEventListener("input", updateRequestPreview);
      field.appendChild(textarea);
      section.appendChild(field);
      state.requestUi.bodyTextarea = textarea;
    }

    const validation = createEl("p", "validation-error", "");
    validation.setAttribute("role", "alert");
    validation.hidden = true;
    state.requestUi.validationEl = validation;
    section.appendChild(validation);
    operationEl.appendChild(section);
  }

  function formatExampleText(value, contentType) {
    if (
      contentType.indexOf("json") !== -1 ||
      (value !== null && typeof value === "object")
    ) {
      try {
        const formatted = JSON.stringify(value, null, 2);
        if (formatted !== undefined) {
          return formatted;
        }
      } catch (err) {
        return String(value);
      }
    }
    return String(value);
  }

  function renderExampleBlock(parent, title, rawEntry, contentType) {
    const entry = resolveLocalRef(state.spec, rawEntry);
    let value = entry;
    let summary = "";
    if (
      entry &&
      typeof entry === "object" &&
      !Array.isArray(entry) &&
      Object.prototype.hasOwnProperty.call(entry, "value")
    ) {
      value = entry.value;
      if (typeof entry.summary === "string") {
        summary = entry.summary;
      }
    }
    const figure = createEl("figure", "code-figure");
    const caption = createEl("figcaption");
    const labelSpan = createEl("span");
    appendTextWithLinks(labelSpan, summary ? title + " - " + summary : title);
    caption.appendChild(labelSpan);
    const text = formatExampleText(value, contentType);
    const copyButton = createEl("button", "secondary", "Copy");
    copyButton.type = "button";
    copyButton.addEventListener("click", function () {
      copyText(text, copyButton);
    });
    caption.appendChild(copyButton);
    const pre = createEl("pre");
    pre.appendChild(createEl("code", "", text));
    figure.appendChild(caption);
    figure.appendChild(pre);
    parent.appendChild(figure);
  }

  function renderResponseExamples(parent, media, contentType) {
    if (media.example !== undefined) {
      renderExampleBlock(parent, "Example", media.example, contentType);
    }
    const examples = media.examples;
    if (examples && typeof examples === "object") {
      Object.keys(examples).forEach(function (key) {
        renderExampleBlock(parent, "Example: " + key, examples[key], contentType);
      });
    }
  }

  function renderResponses(operation) {
    const section = createEl("section", "section-block");
    section.appendChild(createEl("h3", "", "Documented responses"));
    const responses =
      operation.responses && typeof operation.responses === "object"
        ? operation.responses
        : {};
    const statuses = Object.keys(responses);
    if (statuses.length === 0) {
      section.appendChild(createEl("p", "muted", "No documented responses."));
      operationEl.appendChild(section);
      return;
    }
    statuses.forEach(function (status) {
      const responseDef = resolveLocalRef(state.spec, responses[status]);
      if (!responseDef || typeof responseDef !== "object") {
        return;
      }
      const block = createEl("div", "response-doc");
      const heading = createEl("div", "response-doc-heading");
      heading.appendChild(createEl("span", "status-code", status));
      block.appendChild(heading);
      const description = createEl("p");
      appendTextWithLinks(description, responseDef.description || "");
      block.appendChild(description);

      const headers =
        responseDef.headers && typeof responseDef.headers === "object"
          ? responseDef.headers
          : {};
      const headerNames = Object.keys(headers);
      if (headerNames.length > 0) {
        block.appendChild(createEl("h4", "", "Documented response headers"));
        const tableWrap = createEl("div", "table-wrap");
        const table = createEl("table");
        const head = createEl("tr");
        head.appendChild(createEl("th", "", "Header"));
        head.appendChild(createEl("th", "", "Type"));
        head.appendChild(createEl("th", "", "Description"));
        table.appendChild(head);
        headerNames.forEach(function (name) {
          const headerDef = resolveLocalRef(state.spec, headers[name]);
          const schema = headerDef ? resolveLocalRef(state.spec, headerDef.schema) : null;
          const row = createEl("tr");
          row.appendChild(createEl("td", "", name));
          row.appendChild(createEl("td", "", schemaTypeLabel(schema)));
          const descCell = createEl("td");
          appendTextWithLinks(
            descCell,
            headerDef && headerDef.description ? headerDef.description : ""
          );
          row.appendChild(descCell);
          table.appendChild(row);
        });
        tableWrap.appendChild(table);
        block.appendChild(tableWrap);
      }

      const content =
        responseDef.content && typeof responseDef.content === "object"
          ? responseDef.content
          : {};
      Object.keys(content).forEach(function (contentType) {
        const media = resolveLocalRef(state.spec, content[contentType]);
        if (!media || typeof media !== "object") {
          return;
        }
        block.appendChild(
          createEl("p", "field-meta", "Response content type: " + contentType)
        );
        if (media.schema) {
          appendSchemaDetails(block, media.schema);
        }
        renderResponseExamples(block, media, contentType);
      });
      section.appendChild(block);
    });
    operationEl.appendChild(section);
  }

  function buildPreparedRequest() {
    const operationEntry = state.current;
    const ui = state.requestUi;
    if (!operationEntry || !ui) {
      throw new Error("No operation selected");
    }
    const operation = operationEntry.operation;
    const params = new URLSearchParams();
    ui.queryInputs.forEach(function (entry) {
      const value = entry.input.value;
      if (value !== "") {
        params.append(entry.name, value);
      }
    });
    const query = params.toString();
    const candidate = operationEntry.path + (query ? "?" + query : "");
    const targetUrl = safeSameOriginURL(candidate);

    const headers = new Headers();
    let body;
    let bodyContentType = null;
    const bodyDef = getRequestBody(operation);
    if (bodyDef) {
      const content =
        bodyDef.content && typeof bodyDef.content === "object" ? bodyDef.content : {};
      const contentTypes = Object.keys(content);
      bodyContentType = contentTypes.length > 0 ? contentTypes[0] : null;
      if (bodyContentType) {
        headers.set("Content-Type", bodyContentType);
      }
      if (bodyContentType === "application/octet-stream") {
        body =
          ui.fileInput && ui.fileInput.files && ui.fileInput.files.length > 0
            ? ui.fileInput.files[0]
            : null;
      } else if (ui.bodyTextarea) {
        body = ui.bodyTextarea.value;
      }
    } else if (operationEntry.method === "POST") {
      headers.set("Content-Type", "application/json");
    }

    if (
      operationEntry.method !== "GET" &&
      operationEntry.method !== "HEAD" &&
      !headers.has("X-Signet-Request")
    ) {
      headers.set("X-Signet-Request", "1");
    }

    return {
      operationEntry: operationEntry,
      method: operationEntry.method,
      targetUrl: targetUrl,
      headers: headers,
      body: body,
      bodyContentType: bodyContentType,
    };
  }

  function headersToText(headers) {
    const lines = [];
    headers.forEach(function (value, name) {
      lines.push(name + ": " + value);
    });
    return lines.length > 0 ? lines.join("\n") : "(none)";
  }

  function buildCurlPreview(prepared) {
    const parts = ["curl"];
    if (prepared.method !== "GET") {
      parts.push("-X " + prepared.method);
    }
    prepared.headers.forEach(function (value, name) {
      parts.push("-H " + shellQuote(name + ": " + value));
    });
    if (prepared.bodyContentType === "application/octet-stream") {
      if (prepared.body && prepared.body.name) {
        parts.push("--data-binary " + shellQuote("@" + prepared.body.name));
      }
    } else if (
      prepared.body !== undefined &&
      prepared.body !== null &&
      prepared.body !== ""
    ) {
      parts.push("--data-raw " + shellQuote(prepared.body));
    }
    parts.push(shellQuote(prepared.targetUrl.href));
    return parts.join(" \\\n  ");
  }

  function renderPreparedRequest() {
    const section = createEl("section", "section-block");
    section.appendChild(createEl("h3", "", "Prepared request"));

    section.appendChild(createEl("p", "field-meta", "Request URL"));
    const urlEl = createEl("pre", "");
    section.appendChild(urlEl);

    section.appendChild(createEl("p", "field-meta", "Request headers"));
    const headersEl = createEl("pre", "");
    section.appendChild(headersEl);

    const figure = createEl("figure", "code-figure");
    const caption = createEl("figcaption");
    caption.appendChild(createEl("span", "", "curl preview"));
    const copyButton = createEl("button", "secondary", "Copy curl");
    copyButton.type = "button";
    const curlEl = createEl("pre");
    caption.appendChild(copyButton);
    figure.appendChild(caption);
    figure.appendChild(curlEl);
    section.appendChild(figure);
    copyButton.addEventListener("click", function () {
      copyText(curlEl.textContent, copyButton);
    });

    const actions = createEl("div", "actions");
    const sendButton = createEl("button", "", "Send request");
    sendButton.type = "button";
    sendButton.addEventListener("click", handleSend);
    actions.appendChild(sendButton);
    section.appendChild(actions);

    state.requestUi.urlEl = urlEl;
    state.requestUi.headersEl = headersEl;
    state.requestUi.curlEl = curlEl;
    state.requestUi.sendButton = sendButton;
    operationEl.appendChild(section);
  }

  function renderResponseSection() {
    const section = createEl("section", "section-block");
    section.appendChild(createEl("h3", "", "Response"));
    const responseEl = createEl("div");
    responseEl.appendChild(createEl("p", "muted", "No request sent yet."));
    section.appendChild(responseEl);
    state.requestUi.responseEl = responseEl;
    operationEl.appendChild(section);
  }

  function updateRequestPreview() {
    const ui = state.requestUi;
    if (!ui || !ui.urlEl || !state.current) {
      return;
    }
    try {
      const prepared = buildPreparedRequest();
      ui.urlEl.textContent = prepared.targetUrl.href;
      ui.headersEl.textContent = headersToText(prepared.headers);
      ui.curlEl.textContent = buildCurlPreview(prepared);
    } catch (err) {
      ui.urlEl.textContent = "Invalid request: " + (err && err.message ? err.message : String(err));
      ui.headersEl.textContent = "(none)";
      ui.curlEl.textContent = "";
    }
  }

  function renderResponsePending(ui) {
    if (!ui || state.requestUi !== ui || !ui.responseEl) {
      return;
    }
    clearEl(ui.responseEl);
    ui.responseEl.appendChild(createEl("p", "muted", "Sending request..."));
  }

  function renderResponseFailure(ui, message, elapsed) {
    if (!ui || state.requestUi !== ui || !ui.responseEl) {
      return;
    }
    clearEl(ui.responseEl);
    const meta = createEl("div", "response-meta");
    meta.appendChild(
      createEl(
        "span",
        "response-status-error",
        elapsed === null ? "Status: request not sent" : "Status: request failed"
      )
    );
    if (elapsed !== null) {
      meta.appendChild(createEl("span", "", "Time: " + elapsed + " ms"));
    }
    ui.responseEl.appendChild(meta);
    ui.responseEl.appendChild(createEl("p", "validation-error", message));
  }

  async function renderResponse(ui, response, elapsed) {
    if (!ui || state.requestUi !== ui || !ui.responseEl) {
      return;
    }
    clearEl(ui.responseEl);
    if (state.lastObjectUrl) {
      URL.revokeObjectURL(state.lastObjectUrl);
      state.lastObjectUrl = null;
    }

    const meta = createEl("div", "response-meta");
    const statusOk = response.status >= 200 && response.status < 300;
    meta.appendChild(
      createEl(
        "span",
        statusOk ? "response-status-ok" : "response-status-error",
        "Status: " + response.status + " " + response.statusText
      )
    );
    meta.appendChild(createEl("span", "", "Time: " + elapsed + " ms"));
    ui.responseEl.appendChild(meta);

    ui.responseEl.appendChild(createEl("h4", "", "Response headers"));
    const tableWrap = createEl("div", "table-wrap");
    const table = createEl("table");
    const head = createEl("tr");
    head.appendChild(createEl("th", "", "Header"));
    head.appendChild(createEl("th", "", "Value"));
    table.appendChild(head);
    response.headers.forEach(function (value, name) {
      const row = createEl("tr");
      row.appendChild(createEl("td", "", name));
      row.appendChild(createEl("td", "", value));
      table.appendChild(row);
    });
    tableWrap.appendChild(table);
    ui.responseEl.appendChild(tableWrap);

    ui.responseEl.appendChild(createEl("h4", "", "Response body"));
    const contentType = (response.headers.get("content-type") || "").toLowerCase();
    const isBinary =
      contentType !== "" &&
      contentType.indexOf("json") === -1 &&
      contentType.indexOf("text/") === -1 &&
      contentType.indexOf("xml") === -1 &&
      contentType.indexOf("javascript") === -1;

    if (isBinary) {
      const blob = await response.blob();
      if (state.requestUi !== ui || !ui.responseEl) {
        return;
      }
      ui.responseEl.appendChild(
        createEl("p", "", "Binary response: " + formatBytes(blob.size))
      );
      const objectUrl = URL.createObjectURL(blob);
      state.lastObjectUrl = objectUrl;
      const link = createEl("a", "download-link", "Download response (" + blob.size + " bytes)");
      link.setAttribute("href", objectUrl);
      link.setAttribute("download", "signet-response.bin");
      ui.responseEl.appendChild(link);
      return;
    }

    const text = await response.text();
    if (state.requestUi !== ui || !ui.responseEl) {
      return;
    }
    const pre = createEl("pre");
    if (contentType.indexOf("json") !== -1 || contentType === "") {
      try {
        const parsed = JSON.parse(text);
        pre.textContent = JSON.stringify(parsed, null, 2);
      } catch (err) {
        pre.textContent = text;
      }
    } else {
      pre.textContent = text;
    }
    ui.responseEl.appendChild(pre);
  }

  async function handleSend() {
    const ui = state.requestUi;
    const operationEntry = state.current;
    if (!ui || !operationEntry || state.requestUi !== ui) {
      return;
    }
    const operation = operationEntry.operation;
    const confirmText = operation["x-signet-confirm"];
    hideValidation(ui);

    let prepared;
    try {
      prepared = buildPreparedRequest();
    } catch (err) {
      showValidation(ui, "Cannot prepare request: " + (err && err.message ? err.message : String(err)));
      return;
    }

    if (prepared.bodyContentType === "application/octet-stream" && !prepared.body) {
      const message = "No file selected. Choose a binary file before sending.";
      showValidation(ui, message);
      renderResponseFailure(ui, message, null);
      return;
    }

    if (confirmText && !window.confirm(String(confirmText))) {
      return;
    }
    if (state.requestUi !== ui) {
      return;
    }

    const isOta = operationEntry.method === "POST" && operationEntry.path === "/api/ota";
    const timeoutMs = isOta ? 180000 : 30000;
    const controller = new AbortController();
    const timer = window.setTimeout(function () {
      controller.abort();
    }, timeoutMs);
    const startedAt = performance.now();

    if (ui.sendButton) {
      ui.sendButton.disabled = true;
      ui.sendButton.textContent = "Sending...";
    }
    renderResponsePending(ui);

    const fetchOptions = {
      method: prepared.method,
      headers: prepared.headers,
      signal: controller.signal,
    };
    if (prepared.body !== undefined && prepared.body !== null) {
      fetchOptions.body = prepared.body;
    }

    try {
      const response = await fetch(prepared.targetUrl.href, fetchOptions);
      const elapsed = Math.round(performance.now() - startedAt);
      await renderResponse(ui, response, elapsed);
    } catch (err) {
      const elapsed = Math.round(performance.now() - startedAt);
      const aborted =
        err && (err.name === "AbortError" || err.name === "TimeoutError");
      if (confirmText && (aborted || err instanceof TypeError)) {
        renderResponseFailure(
          ui,
          "The request stopped before a response arrived. The device may be restarting; wait a few seconds and reconnect, then retry.",
          elapsed
        );
      } else if (aborted) {
        renderResponseFailure(ui, "Request timed out after " + timeoutMs + " ms.", elapsed);
      } else {
        renderResponseFailure(
          ui,
          "Network request failed: " + (err && err.message ? err.message : String(err)),
          elapsed
        );
      }
    } finally {
      window.clearTimeout(timer);
      if (ui.sendButton) {
        ui.sendButton.disabled = false;
        ui.sendButton.textContent = "Send request";
      }
    }
  }

  function appendParagraphs(parent, value) {
    if (typeof value === "string") {
      if (value.trim()) {
        const paragraph = createEl("p");
        appendTextWithLinks(paragraph, value);
        parent.appendChild(paragraph);
      }
    } else if (Array.isArray(value)) {
      value.forEach(function (item) {
        if (typeof item === "string" && item.trim()) {
          const paragraph = createEl("p");
          appendTextWithLinks(paragraph, item);
          parent.appendChild(paragraph);
        }
      });
    }
  }

  function renderGuide() {
    clearEl(guideEl);
    guideEl.appendChild(createEl("h2", "", "Integration guide"));
    const spec = state.spec;
    if (spec && spec.info && spec.info.description) {
      appendParagraphs(guideEl, spec.info.description);
    }
    const guide = spec ? spec["x-signet-guide"] : null;
    if (!guide || typeof guide !== "object") {
      guideEl.appendChild(
        createEl("p", "muted", "No integration guide is present in the OpenAPI document.")
      );
      return;
    }
    if (guide.intro !== undefined) {
      appendParagraphs(guideEl, guide.intro);
    }
    const sections = Array.isArray(guide.sections) ? guide.sections : [];
    sections.forEach(function (section) {
      if (!section || typeof section !== "object") {
        return;
      }
      const sectionEl = createEl("section", "guide-section");
      if (section.id) {
        sectionEl.setAttribute("id", "guide-" + String(section.id));
      }
      sectionEl.appendChild(createEl("h3", "", section.title || "Untitled section"));
      const body = Array.isArray(section.body) ? section.body : [];
      body.forEach(function (paragraph) {
        if (typeof paragraph === "string") {
          sectionEl.appendChild(createEl("p", "", paragraph));
        }
      });
      const codeEntries = Array.isArray(section.code) ? section.code : [];
      codeEntries.forEach(function (entry) {
        if (!entry || typeof entry !== "object") {
          return;
        }
        const figure = createEl("figure", "code-figure");
        const caption = createEl("figcaption");
        caption.appendChild(createEl("span", "", entry.title || "Example"));
        const copyButton = createEl("button", "secondary", "Copy");
        copyButton.type = "button";
        const pre = createEl("pre");
        const codeEl = createEl("code", "", entry.text || "");
        pre.appendChild(codeEl);
        copyButton.addEventListener("click", function () {
          copyText(String(entry.text || ""), copyButton);
        });
        caption.appendChild(copyButton);
        figure.appendChild(caption);
        figure.appendChild(pre);
        sectionEl.appendChild(figure);
      });
      guideEl.appendChild(sectionEl);
    });
  }

  function fallbackCopy(text) {
    const area = document.createElement("textarea");
    area.value = text;
    area.setAttribute("readonly", "");
    area.className = "clipboard-helper";
    document.body.appendChild(area);
    area.select();
    let copied = false;
    try {
      copied = document.execCommand("copy");
    } catch (err) {
      copied = false;
    }
    document.body.removeChild(area);
    return copied;
  }

  async function copyText(text, button) {
    let copied = false;
    try {
      if (navigator.clipboard && typeof navigator.clipboard.writeText === "function") {
        await navigator.clipboard.writeText(text);
        copied = true;
      }
    } catch (err) {
      copied = false;
    }
    if (!copied) {
      copied = fallbackCopy(text);
    }
    const original = button.textContent;
    button.textContent = copied ? "Copied" : "Copy failed";
    window.setTimeout(function () {
      button.textContent = original;
    }, 1400);
  }

  async function loadSpec() {
    const specUrl = safeSameOriginURL("/api/openapi.json");
    try {
      const response = await fetch(specUrl, {
        cache: "no-store",
        headers: { Accept: "application/json" },
      });
      if (!response.ok) {
        throw new Error("HTTP " + response.status + " " + response.statusText);
      }
      const text = await response.text();
      let spec;
      try {
        spec = JSON.parse(text);
      } catch (err) {
        throw new Error("The specification is not valid JSON");
      }
      if (!spec || typeof spec !== "object" || !spec.paths) {
        throw new Error("The specification is missing paths");
      }
      state.spec = spec;
      state.operations = collectOperations(spec);
      errorEl.hidden = true;
      clearEl(errorEl);
      baseEl.textContent = window.location.origin;
      renderSidebar();
      selectGuide();
    } catch (err) {
      showLoadError(err && err.message ? err.message : String(err));
    }
  }

  function init() {
    if (!sidebarEl || !mainEl || !errorEl || !operationEl || !guideEl || !baseEl) {
      return;
    }
    baseEl.textContent = window.location.origin;
    loadSpec();
  }

  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", init);
  } else {
    init();
  }
})();
