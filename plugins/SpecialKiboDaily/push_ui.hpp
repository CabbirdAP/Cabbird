#pragma once

// Azur Daily push settings page (overview, channels, history).

#define PUSH_HAS_UI(uiPtr, field) \
    ((uiPtr) != nullptr && \
     (uiPtr)->struct_size >= offsetof(CabbirdUiServiceV1, field) + sizeof((uiPtr)->field) && \
     (uiPtr)->field != nullptr)

void PushTextWrapped(const CabbirdUiServiceV1* ui, std::string_view value) {
    if (PUSH_HAS_UI(ui, text_wrapped)) ui->text_wrapped(ui->user, StringView(value));
    else ui->text(ui->user, StringView(value));
}

void PushNextFullWidth(const CabbirdUiServiceV1* ui) {
    if (PUSH_HAS_UI(ui, set_next_item_width)) ui->set_next_item_width(ui->user, -1.0f);
}

void PushIndent(const CabbirdUiServiceV1* ui, float x) {
    if (PUSH_HAS_UI(ui, set_cursor_pos_x)) ui->set_cursor_pos_x(ui->user, x);
}

void PushSameLine(const CabbirdUiServiceV1* ui, float spacing = 8.0f) {
    if (PUSH_HAS_UI(ui, same_line)) ui->same_line(ui->user, 0.0f, spacing);
}

void PushLinkIfSupported(const CabbirdUiServiceV1* ui, std::string_view label, std::string_view url) {
    if (PUSH_HAS_UI(ui, text_link)) ui->text_link(ui->user, StringView(label), StringView(url));
}

bool PushHasTable(const CabbirdUiServiceV1* ui) noexcept {
    return PUSH_HAS_UI(ui, begin_table) && PUSH_HAS_UI(ui, table_next_row) &&
           PUSH_HAS_UI(ui, table_next_column) && PUSH_HAS_UI(ui, end_table);
}

template <std::size_t N>
void PushFillBuffer(std::array<char, N>& buf, const std::string& val) {
    buf.fill('\0');
    std::memcpy(buf.data(), val.c_str(), (std::min)(val.size(), N - 1));
}

template <std::size_t N>
void PushLabeledInput(const CabbirdUiServiceV1* ui, const std::string& caption, const char* id,
                      std::array<char, N>& buf, std::string& out,
                      uint32_t flags = CABBIRD_UI_TEXT_INPUT_V1_NONE) {
    PushIndent(ui, 18.0f);
    ui->text(ui->user, StringView(caption));
    PushIndent(ui, 18.0f);
    PushNextFullWidth(ui);
    if (ui->input_text(ui->user, StringView(id), buf.data(), buf.size(), flags)) out = buf.data();
}

bool PushChannelHeader(skd_push::Service& p, const char* id, const std::string& title, bool enabled, bool open) {
    const auto* ui = p.ui;
    const auto badge = enabled ? p.Tr("push.channel.state.on", "[ON]") : p.Tr("push.channel.state.off", "[OFF]");
    std::string label = badge + " " + title + (open ? "   -###skd-push-ch-" : "   +###skd-push-ch-") + id;
    if (PUSH_HAS_UI(ui, button_selected)) {
        if (ui->button_selected(ui->user, StringView(label), -1.0f, 0.0f, enabled ? 1 : 0, 1)) open = !open;
    } else {
        if (ui->button(ui->user, StringView(label), -1.0f, 0.0f)) open = !open;
    }
    return open;
}

void PushQueueSingleTest(skd_push::Service& p, const skd_push::Settings& s, const char* channelId) {
    p.SaveSettings(s);
    const auto name = p.ChannelName(channelId);
    std::string_view args[]{name};
    const auto body = p.Fmt("push.test_single_body", "Test notification from Azur Daily push ({0})", args);
    p.EnqueueOne(skd_push::Outgoing{body, true, channelId, s});
}

void DrawPushOverview(skd_push::Service& p, skd_push::Settings& s,
                      const std::vector<std::string>& enabledNames,
                      const std::string& lastSuccess, const std::string& lastError,
                      const std::string& monitorError, const std::deque<skd_push::HistoryEntry>& history,
                      const skd_push::RouteFilterState& routeFilter) {
    const auto* ui = p.ui;
    const auto sep = p.Tr("push.common.sep", ", ");

    PushTextWrapped(ui, p.Tr("push.scope", "These channels are separate from regional alerts. Avoid enabling the same events in Capture Notify."));
    int enabled = s.enabled;
    const auto enabledLabel = p.Tr("push.settings.enabled", "Enable capture push (master switch)") + "###skd-push-enabled";
    if (ui->checkbox(ui->user, StringView(enabledLabel), &enabled)) s.enabled = enabled;

    int vf = s.filterByRouteList;
    const auto filterLabel = p.Tr("push.settings.filter_route",
        "Filter rare pushes by Route Capture target list (Recommended)") + "###skd-push-filter-route";
    if (ui->checkbox(ui->user, StringView(filterLabel), &vf)) s.filterByRouteList = vf;
    if (s.filterByRouteList) {
        PushIndent(ui, 18.0f);
        if (!routeFilter.configFound) {
            PushTextWrapped(ui, p.Tr("push.filter.no_config", "Route Capture config not found"));
        } else if (routeFilter.displayNames.empty()) {
            PushTextWrapped(ui, p.Tr("push.filter.empty",
                "Synced list is empty (0 species); select targets in Route Capture"));
        } else {
            const auto cnt = std::to_string(routeFilter.displayNames.size());
            const auto names = skd_push::Service::JoinNames(routeFilter.displayNames, sep);
            std::string_view args[]{cnt, names};
            PushTextWrapped(ui, p.Fmt("push.filter.synced", "Synced targets ({0}): {1}", args));
        }
    }

    ui->separator(ui->user);
    if (PushHasTable(ui) && ui->begin_table(ui->user, StringView("##skd-push-summary"), 2,
            CABBIRD_UI_TABLE_V1_SIZING_STRETCH_PROP, 0.0f, 0.0f)) {
        auto row = [&](const std::string& k, const std::string& v) {
            ui->table_next_row(ui->user);
            ui->table_next_column(ui->user);
            ui->text(ui->user, StringView(k));
            ui->table_next_column(ui->user);
            ui->text(ui->user, StringView(v));
        };
        std::string chSummary;
        if (enabledNames.empty()) {
            chSummary = p.Tr("push.status.channels_none", "0 (configure in Channels tab)");
        } else {
            const auto cnt = std::to_string(enabledNames.size());
            const auto names = skd_push::Service::JoinNames(enabledNames, sep);
            std::string_view args[]{cnt, names};
            chSummary = p.Fmt("push.status.channels_some", "{0}: {1}", args);
        }
        row(p.Tr("push.status.channels", "Active channels"), chSummary);
        if (!p.logFound.load(std::memory_order_relaxed))
            row(p.Tr("push.status.log", "Runtime log"), p.Tr("push.status.log_missing", "Log file not found"));
        if (s.enabled && !monitorError.empty())
            row(p.Tr("push.status.monitor", "Bestiary monitor"), monitorError);
        ui->end_table(ui->user);
    }

    ui->separator(ui->user);
    ui->text(ui->user, StringView(p.Tr("push.settings.events", "Push events")));

    int vDiscovery = s.notifyDiscovery;
    const auto evDiscovery = p.Tr("push.settings.notify_discovery",
        "Special discovery push (special Kibo spotted in the overworld)") + "###skd-push-ev-discovery";
    if (ui->checkbox(ui->user, StringView(evDiscovery), &vDiscovery)) s.notifyDiscovery = vDiscovery;

    int vHatch = s.notifyHatch;
    const auto evHatch = p.Tr("push.settings.notify_hatch",
        "Special hatch push (special Kibo hatched)") + "###skd-push-ev-hatch";
    if (ui->checkbox(ui->user, StringView(evHatch), &vHatch)) s.notifyHatch = vHatch;

    int v1 = s.notifySpecial;
    const auto evSpecial = p.Tr("push.settings.notify_special",
        "Special sighted in Route Capture log (Color / Flash / Star)") + "###skd-push-ev-special";
    if (ui->checkbox(ui->user, StringView(evSpecial), &v1)) s.notifySpecial = v1;

    int v2 = s.notifyCapture;
    const auto evCapture = p.Tr("push.settings.notify_capture",
        "Special captured (ordinary captures ignored)") + "###skd-push-ev-capture";
    if (ui->checkbox(ui->user, StringView(evCapture), &v2)) s.notifyCapture = v2;

    int vStall = s.notifyStall;
    const auto evStall = p.Tr("push.settings.notify_stall", "Stall alert (recommended)") + "###skd-push-ev-stall";
    if (ui->checkbox(ui->user, StringView(evStall), &vStall)) s.notifyStall = vStall;

    int v3 = s.notifyFail;
    const auto evFail = p.Tr("push.settings.notify_fail", "Capture failed") + "###skd-push-ev-fail";
    if (ui->checkbox(ui->user, StringView(evFail), &v3)) s.notifyFail = v3;

    ui->separator(ui->user);
    const auto testAllLabel = p.Tr("push.button.test_all", "Test all enabled channels") + "###skd-push-test-all";
    if (ui->button_enabled(ui->user, StringView(testAllLabel), -1.0f, 0.0f, enabledNames.empty() ? 0 : 1)) {
        p.SaveSettings(s);
        const auto testBody = p.Tr("push.test_all_body", "Test notification from Azur Daily push");
        p.EnqueueOne(skd_push::Outgoing{testBody, true, {}, s});
    }

    if (!lastSuccess.empty() || !lastError.empty()) {
        ui->separator(ui->user);
        if (!lastSuccess.empty()) {
            std::string_view args[]{lastSuccess};
            PushTextWrapped(ui, p.Fmt("push.status.last_ok", "Last sent: {0}", args));
        }
        if (!lastError.empty()) {
            std::string_view args[]{lastError};
            PushTextWrapped(ui, p.Fmt("push.status.last_err", "Last error: {0}", args));
        }
    }

    if (!history.empty()) {
        ui->separator(ui->user);
        ui->text(ui->user, StringView(p.Tr("push.status.history_recent", "Recent pushes")));
        const auto okTag = p.Tr("push.history.ok", "[OK]");
        const auto failTag = p.Tr("push.history.fail", "[FAIL]");
        std::size_t shown = 0;
        for (const auto& item : history) {
            if (shown++ >= 5) break;
            PushTextWrapped(ui, "[" + item.stamp + "] " + (item.ok ? okTag : failTag) + " " + item.summary);
        }
    }
}

void DrawPushChannels(skd_push::Service& p, skd_push::Settings& s,
                      const std::vector<std::string>& enabledNames) {
    const auto* ui = p.ui;
    const auto sep = p.Tr("push.common.sep", ", ");
    if (enabledNames.empty()) {
        PushTextWrapped(ui, p.Tr("push.channels.none_hint", "Enable one or more channels below"));
    } else {
        const auto names = skd_push::Service::JoinNames(enabledNames, sep);
        std::string_view args[]{names};
        PushTextWrapped(ui, p.Fmt("push.channels.active_list", "Enabled: {0}", args));
    }
    ui->separator(ui->user);

    // 1. SMTP Mail
    p.expanded[0] = PushChannelHeader(p, "smtp", p.Tr("push.channel.smtp.title", "SMTP Mail (QQ / 163 / Gmail)"),
        s.smtpEnabled != 0, p.expanded[0]);
    if (p.expanded[0]) {
        PushIndent(ui, 18.0f);
        int en = s.smtpEnabled;
        const auto enLbl = p.Tr("push.channel.enable", "Enable") + "###skd-push-smtp-en";
        if (ui->checkbox(ui->user, StringView(enLbl), &en)) s.smtpEnabled = en;
        PushIndent(ui, 18.0f);
        const auto preQq = p.Tr("push.preset.qq", "QQ Mail") + "###skd-push-pre-qq";
        if (ui->button(ui->user, StringView(preQq), 0.0f, 0.0f)) {
            s.smtpHost = "smtp.qq.com"; s.smtpPort = 465; PushFillBuffer(p.bufSmtpHost, s.smtpHost);
        }
        PushSameLine(ui);
        const auto pre163 = p.Tr("push.preset.163", "163 Mail") + "###skd-push-pre-163";
        if (ui->button(ui->user, StringView(pre163), 0.0f, 0.0f)) {
            s.smtpHost = "smtp.163.com"; s.smtpPort = 465; PushFillBuffer(p.bufSmtpHost, s.smtpHost);
        }
        PushSameLine(ui);
        const auto preGmail = p.Tr("push.preset.gmail", "Gmail") + "###skd-push-pre-gmail";
        if (ui->button(ui->user, StringView(preGmail), 0.0f, 0.0f)) {
            s.smtpHost = "smtp.gmail.com"; s.smtpPort = 465; PushFillBuffer(p.bufSmtpHost, s.smtpHost);
        }
        PushLabeledInput(ui, p.Tr("push.field.smtp_host", "SMTP host (default smtp.qq.com)"),
            "###skd-push-in-smtp-host", p.bufSmtpHost, s.smtpHost);
        PushIndent(ui, 18.0f);
        ui->text(ui->user, StringView(p.Tr("push.field.smtp_port", "SSL port (default 465)")));
        PushIndent(ui, 18.0f);
        PushNextFullWidth(ui);
        std::uint32_t port = s.smtpPort;
        if (PUSH_HAS_UI(ui, input_uint32) && ui->input_uint32(ui->user, StringView("###skd-push-in-smtp-port"), &port, 1, 10)) {
            if (port >= 1 && port <= 65535) s.smtpPort = port;
        }
        PushLabeledInput(ui, p.Tr("push.field.smtp_sender", "Sender email"),
            "###skd-push-in-smtp-sender", p.bufSender, s.sender);
        PushLabeledInput(ui, p.Tr("push.field.smtp_auth", "SMTP authorization code"),
            "###skd-push-in-smtp-auth", p.bufAuth, s.authCode, CABBIRD_UI_TEXT_INPUT_V1_PASSWORD);
        PushLabeledInput(ui, p.Tr("push.field.smtp_recipient", "Recipient email (blank = self)"),
            "###skd-push-in-smtp-rcpt", p.bufRecipient, s.recipient);
        PushIndent(ui, 18.0f);
        const auto testLbl = p.Tr("push.button.test_channel", "Test this channel") + "###skd-push-test-smtp";
        if (ui->button(ui->user, StringView(testLbl), 180.0f, 0.0f)) PushQueueSingleTest(p, s, "smtp");
    }

    // 2. ServerChan
    p.expanded[1] = PushChannelHeader(p, "sc", p.Tr("push.channel.serverchan.title", "ServerChan (WeChat)"),
        s.serverChanEnabled != 0, p.expanded[1]);
    if (p.expanded[1]) {
        PushIndent(ui, 18.0f);
        int en = s.serverChanEnabled;
        const auto enLbl = p.Tr("push.channel.enable", "Enable") + "###skd-push-sc-en";
        if (ui->checkbox(ui->user, StringView(enLbl), &en)) s.serverChanEnabled = en;
        PushIndent(ui, 18.0f);
        PushLinkIfSupported(ui, p.Tr("push.link.serverchan", "Get SendKey on ServerChan"), "https://sct.ftqq.com/");
        PushLabeledInput(ui, p.Tr("push.field.serverchan_key", "SendKey (SCT / sctp) or full URL"),
            "###skd-push-in-sc-key", p.bufServerChanKey, s.serverChanKey, CABBIRD_UI_TEXT_INPUT_V1_PASSWORD);
        PushIndent(ui, 18.0f);
        const auto testLbl = p.Tr("push.button.test_channel", "Test this channel") + "###skd-push-test-sc";
        if (ui->button(ui->user, StringView(testLbl), 180.0f, 0.0f)) PushQueueSingleTest(p, s, "serverchan");
    }

    // 3. PushPlus
    p.expanded[2] = PushChannelHeader(p, "pp", p.Tr("push.channel.pushplus.title", "PushPlus (WeChat)"),
        s.pushPlusEnabled != 0, p.expanded[2]);
    if (p.expanded[2]) {
        PushIndent(ui, 18.0f);
        int en = s.pushPlusEnabled;
        const auto enLbl = p.Tr("push.channel.enable", "Enable") + "###skd-push-pp-en";
        if (ui->checkbox(ui->user, StringView(enLbl), &en)) s.pushPlusEnabled = en;
        PushIndent(ui, 18.0f);
        PushLinkIfSupported(ui, p.Tr("push.link.pushplus", "Get Token on PushPlus"), "https://www.pushplus.plus/");
        PushLabeledInput(ui, p.Tr("push.field.pushplus_token", "Token"),
            "###skd-push-in-pp-token", p.bufPushPlusToken, s.pushPlusToken, CABBIRD_UI_TEXT_INPUT_V1_PASSWORD);
        PushLabeledInput(ui, p.Tr("push.field.pushplus_topic", "Topic (optional, blank for personal)"),
            "###skd-push-in-pp-topic", p.bufPushPlusTopic, s.pushPlusTopic);
        PushIndent(ui, 18.0f);
        const auto testLbl = p.Tr("push.button.test_channel", "Test this channel") + "###skd-push-test-pp";
        if (ui->button(ui->user, StringView(testLbl), 180.0f, 0.0f)) PushQueueSingleTest(p, s, "pushplus");
    }

    // 4. Bark
    p.expanded[3] = PushChannelHeader(p, "bark", p.Tr("push.channel.bark.title", "Bark (iOS)"),
        s.barkEnabled != 0, p.expanded[3]);
    if (p.expanded[3]) {
        PushIndent(ui, 18.0f);
        int en = s.barkEnabled;
        const auto enLbl = p.Tr("push.channel.enable", "Enable") + "###skd-push-bark-en";
        if (ui->checkbox(ui->user, StringView(enLbl), &en)) s.barkEnabled = en;
        PushLabeledInput(ui, p.Tr("push.field.bark_url", "Device Key or full Bark URL"),
            "###skd-push-in-bark-url", p.bufBarkUrl, s.barkUrl, CABBIRD_UI_TEXT_INPUT_V1_PASSWORD);
        PushLabeledInput(ui, p.Tr("push.field.bark_group", "Group (optional)"),
            "###skd-push-in-bark-group", p.bufBarkGroup, s.barkGroup);
        PushLabeledInput(ui, p.Tr("push.field.bark_sound", "Sound (optional, e.g. minuet)"),
            "###skd-push-in-bark-sound", p.bufBarkSound, s.barkSound);
        PushIndent(ui, 18.0f);
        const auto testLbl = p.Tr("push.button.test_channel", "Test this channel") + "###skd-push-test-bark";
        if (ui->button(ui->user, StringView(testLbl), 180.0f, 0.0f)) PushQueueSingleTest(p, s, "bark");
    }

    // 5. WeCom
    p.expanded[4] = PushChannelHeader(p, "wecom", p.Tr("push.channel.wecom.title", "WeCom Bot Webhook"),
        s.weComEnabled != 0, p.expanded[4]);
    if (p.expanded[4]) {
        PushIndent(ui, 18.0f);
        int en = s.weComEnabled;
        const auto enLbl = p.Tr("push.channel.enable", "Enable") + "###skd-push-wecom-en";
        if (ui->checkbox(ui->user, StringView(enLbl), &en)) s.weComEnabled = en;
        PushLabeledInput(ui, p.Tr("push.field.webhook_url", "Webhook URL"),
            "###skd-push-in-wecom-url", p.bufWeCom, s.weComWebhook, CABBIRD_UI_TEXT_INPUT_V1_PASSWORD);
        PushIndent(ui, 18.0f);
        const auto testLbl = p.Tr("push.button.test_channel", "Test this channel") + "###skd-push-test-wecom";
        if (ui->button(ui->user, StringView(testLbl), 180.0f, 0.0f)) PushQueueSingleTest(p, s, "wecom");
    }

    // 6. DingTalk
    p.expanded[5] = PushChannelHeader(p, "ding", p.Tr("push.channel.dingtalk.title", "DingTalk Bot Webhook"),
        s.dingTalkEnabled != 0, p.expanded[5]);
    if (p.expanded[5]) {
        PushIndent(ui, 18.0f);
        int en = s.dingTalkEnabled;
        const auto enLbl = p.Tr("push.channel.enable", "Enable") + "###skd-push-ding-en";
        if (ui->checkbox(ui->user, StringView(enLbl), &en)) s.dingTalkEnabled = en;
        PushIndent(ui, 18.0f);
        PushTextWrapped(ui, p.Tr("push.hint.keyword",
            "If keyword security is enabled, add keywords matching found/caught/test titles"));
        PushLabeledInput(ui, p.Tr("push.field.webhook_url", "Webhook URL"),
            "###skd-push-in-ding-url", p.bufDingTalk, s.dingTalkWebhook, CABBIRD_UI_TEXT_INPUT_V1_PASSWORD);
        PushIndent(ui, 18.0f);
        const auto testLbl = p.Tr("push.button.test_channel", "Test this channel") + "###skd-push-test-ding";
        if (ui->button(ui->user, StringView(testLbl), 180.0f, 0.0f)) PushQueueSingleTest(p, s, "dingtalk");
    }

    // 7. Feishu
    p.expanded[6] = PushChannelHeader(p, "feishu", p.Tr("push.channel.feishu.title", "Feishu Bot Webhook"),
        s.feishuEnabled != 0, p.expanded[6]);
    if (p.expanded[6]) {
        PushIndent(ui, 18.0f);
        int en = s.feishuEnabled;
        const auto enLbl = p.Tr("push.channel.enable", "Enable") + "###skd-push-feishu-en";
        if (ui->checkbox(ui->user, StringView(enLbl), &en)) s.feishuEnabled = en;
        PushIndent(ui, 18.0f);
        PushTextWrapped(ui, p.Tr("push.hint.keyword",
            "If keyword security is enabled, add keywords matching found/caught/test titles"));
        PushLabeledInput(ui, p.Tr("push.field.webhook_url", "Webhook URL"),
            "###skd-push-in-feishu-url", p.bufFeishu, s.feishuWebhook, CABBIRD_UI_TEXT_INPUT_V1_PASSWORD);
        PushIndent(ui, 18.0f);
        const auto testLbl = p.Tr("push.button.test_channel", "Test this channel") + "###skd-push-test-feishu";
        if (ui->button(ui->user, StringView(testLbl), 180.0f, 0.0f)) PushQueueSingleTest(p, s, "feishu");
    }

    // 8. Discord
    p.expanded[7] = PushChannelHeader(p, "discord", p.Tr("push.channel.discord.title", "Discord Webhook"),
        s.discordEnabled != 0, p.expanded[7]);
    if (p.expanded[7]) {
        PushIndent(ui, 18.0f);
        int en = s.discordEnabled;
        const auto enLbl = p.Tr("push.channel.enable", "Enable") + "###skd-push-dc-en";
        if (ui->checkbox(ui->user, StringView(enLbl), &en)) s.discordEnabled = en;
        PushLabeledInput(ui, p.Tr("push.field.webhook_url", "Webhook URL"),
            "###skd-push-in-dc-url", p.bufDiscord, s.discordWebhook, CABBIRD_UI_TEXT_INPUT_V1_PASSWORD);
        PushIndent(ui, 18.0f);
        const auto testLbl = p.Tr("push.button.test_channel", "Test this channel") + "###skd-push-test-dc";
        if (ui->button(ui->user, StringView(testLbl), 180.0f, 0.0f)) PushQueueSingleTest(p, s, "discord");
    }

    // 9. Telegram
    p.expanded[8] = PushChannelHeader(p, "tg", p.Tr("push.channel.telegram.title", "Telegram Bot"),
        s.telegramEnabled != 0, p.expanded[8]);
    if (p.expanded[8]) {
        PushIndent(ui, 18.0f);
        int en = s.telegramEnabled;
        const auto enLbl = p.Tr("push.channel.enable", "Enable") + "###skd-push-tg-en";
        if (ui->checkbox(ui->user, StringView(enLbl), &en)) s.telegramEnabled = en;
        PushLabeledInput(ui, p.Tr("push.field.tg_api", "API base URL (default https://api.telegram.org)"),
            "###skd-push-in-tg-api", p.bufTgApi, s.telegramApi);
        PushLabeledInput(ui, p.Tr("push.field.tg_token", "Bot Token"),
            "###skd-push-in-tg-token", p.bufTgToken, s.telegramToken, CABBIRD_UI_TEXT_INPUT_V1_PASSWORD);
        PushLabeledInput(ui, p.Tr("push.field.tg_chat", "Chat ID"),
            "###skd-push-in-tg-chat", p.bufTgChatId, s.telegramChatId);
        PushIndent(ui, 18.0f);
        const auto testLbl = p.Tr("push.button.test_channel", "Test this channel") + "###skd-push-test-tg";
        if (ui->button(ui->user, StringView(testLbl), 180.0f, 0.0f)) PushQueueSingleTest(p, s, "telegram");
    }

    // 10. Custom Webhook
    p.expanded[9] = PushChannelHeader(p, "custom", p.Tr("push.channel.custom.title", "Custom Webhook (NapCat / OneBot / JSON)"),
        s.customEnabled != 0, p.expanded[9]);
    if (p.expanded[9]) {
        PushIndent(ui, 18.0f);
        int en = s.customEnabled;
        const auto enLbl = p.Tr("push.channel.enable", "Enable") + "###skd-push-custom-en";
        if (ui->checkbox(ui->user, StringView(enLbl), &en)) s.customEnabled = en;
        PushLabeledInput(ui, p.Tr("push.field.webhook_url", "Webhook URL"),
            "###skd-push-in-custom-url", p.bufCustom, s.customWebhook, CABBIRD_UI_TEXT_INPUT_V1_PASSWORD);
        PushIndent(ui, 18.0f);
        const auto testLbl = p.Tr("push.button.test_channel", "Test this channel") + "###skd-push-test-custom";
        if (ui->button(ui->user, StringView(testLbl), 180.0f, 0.0f)) PushQueueSingleTest(p, s, "custom");
    }
}

void DrawPushHistory(skd_push::Service& p, const std::string& lastSuccess, const std::string& lastError,
                     const std::deque<skd_push::HistoryEntry>& history) {
    const auto* ui = p.ui;
    const auto logPathUtf8 = skd_push::PathUtf8(p.logPath);
    std::string_view logArgs[]{logPathUtf8};
    PushTextWrapped(ui, p.Fmt("push.status.log_path", "Log file: {0}", logArgs));
    if (!lastSuccess.empty()) {
        std::string_view args[]{lastSuccess};
        PushTextWrapped(ui, p.Fmt("push.status.last_ok", "Last sent: {0}", args));
    }
    if (!lastError.empty()) {
        std::string_view args[]{lastError};
        PushTextWrapped(ui, p.Fmt("push.status.last_err", "Last error: {0}", args));
    }
    ui->separator(ui->user);
    ui->text(ui->user, StringView(p.Tr("push.status.history_all", "Push history")));
    if (history.empty()) {
        ui->text(ui->user, StringView(p.Tr("push.status.none", "None")));
    } else {
        const auto okTag = p.Tr("push.history.ok", "[OK]");
        const auto failTag = p.Tr("push.history.fail", "[FAIL]");
        for (const auto& item : history)
            PushTextWrapped(ui, "[" + item.stamp + "] " + (item.ok ? okTag : failTag) + " " + item.summary);
    }
}

void DrawPushPage(const CabbirdUiServiceV1* ui, Context& c) {
    auto& p = c.push;
    if (!p.ready || !p.running.load() || !p.ui || !PUSH_HAS_UI(p.ui, button_enabled) || !PUSH_HAS_UI(p.ui, input_text)) {
        DailyLine(ui, StringView(c.text.Text("push.unavailable", "Push is unavailable")));
        return;
    }
    if (p.canImport) {
        const int result = p.importResult.load();
        if (result == 1) {
            std::optional<skd_push::Settings> candidate;
            {
                std::scoped_lock guard(p.lock);
                candidate = std::move(p.imported);
            }
            if (candidate) {
                p.SaveSettings(*candidate);
                p.drawInit = false;
                p.canImport = false;
            }
        } else {
            const auto label = p.Tr("push.import", "Import Capture Notify channels (including keys, initially off)");
            if (ui->button_enabled(ui->user, StringView(label), -1.0f, 0.0f, result != 2)) {
                p.importResult = 2;
                p.importRequested = true;
                p.queueCv.notify_one();
                return;
            }
            if (result < 0) PushTextWrapped(ui, p.Tr("push.import_error", "Could not read Capture Notify settings."));
            if (result == 2) return;
        }
    }
    if (!p.drawInit) {
        {
            std::scoped_lock guard(p.lock);
            p.drawSettings = p.settings;
        }
        PushFillBuffer(p.bufSmtpHost, p.drawSettings.smtpHost);
        PushFillBuffer(p.bufSender, p.drawSettings.sender);
        PushFillBuffer(p.bufAuth, p.drawSettings.authCode);
        PushFillBuffer(p.bufRecipient, p.drawSettings.recipient);
        PushFillBuffer(p.bufServerChanKey, p.drawSettings.serverChanKey);
        PushFillBuffer(p.bufPushPlusToken, p.drawSettings.pushPlusToken);
        PushFillBuffer(p.bufPushPlusTopic, p.drawSettings.pushPlusTopic);
        PushFillBuffer(p.bufBarkUrl, p.drawSettings.barkUrl);
        PushFillBuffer(p.bufBarkGroup, p.drawSettings.barkGroup);
        PushFillBuffer(p.bufBarkSound, p.drawSettings.barkSound);
        PushFillBuffer(p.bufWeCom, p.drawSettings.weComWebhook);
        PushFillBuffer(p.bufDingTalk, p.drawSettings.dingTalkWebhook);
        PushFillBuffer(p.bufFeishu, p.drawSettings.feishuWebhook);
        PushFillBuffer(p.bufDiscord, p.drawSettings.discordWebhook);
        PushFillBuffer(p.bufTgApi, p.drawSettings.telegramApi);
        PushFillBuffer(p.bufTgToken, p.drawSettings.telegramToken);
        PushFillBuffer(p.bufTgChatId, p.drawSettings.telegramChatId);
        PushFillBuffer(p.bufCustom, p.drawSettings.customWebhook);
        p.drawInit = true;
    }

    auto& s = p.drawSettings;
    std::string lastSuccess, lastError, monitorError;
    std::deque<skd_push::HistoryEntry> history;
    skd_push::RouteFilterState routeFilter;
    {
        std::scoped_lock guard(p.lock);
        lastSuccess = p.lastSuccess;
        lastError = p.lastError;
        monitorError = p.monitorError;
        history = p.history;
        routeFilter = p.routeFilter;
    }
    const auto enabledNames = p.EnabledChannelNames(s);
    const std::array tabs{p.Tr("push.tab.overview", "Overview") + "###skd-push-tab-overview",
                          p.Tr("push.tab.channels", "Channels") + "###skd-push-tab-channels",
                          p.Tr("push.tab.history", "History") + "###skd-push-tab-history"};
    JournalRow row(ui);
    for (std::size_t i = 0; i < tabs.size(); ++i) {
        row.Next(tabs[i].substr(0, tabs[i].find("###")), i == 0);
        if (DailyButton(ui, tabs[i], i == p.selectedTab)) p.selectedTab = i;
    }
    if (p.selectedTab == 1) DrawPushChannels(p, s, enabledNames);
    else if (p.selectedTab == 2) DrawPushHistory(p, lastSuccess, lastError, history);
    else DrawPushOverview(p, s, enabledNames, lastSuccess, lastError, monitorError, history, routeFilter);
    p.SaveSettings(s);
}
