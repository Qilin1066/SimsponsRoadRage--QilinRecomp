package io.github.qilin1066.roadrage;

// What `qilin identify` says a disc is (recomp/src/identify.hpp): one line of JSON.
final class Identity {
    final Game game;       // null: none this app builds
    final String message;  // for the player, where it can't be used

    Identity(String json) {
        game = Game.find(field(json, "game"));
        message = field(json, "message");
    }

    // A text field of an object, "" without it. (In a string a quote has a backslash before it, so a field's name
    // isn't found inside another's text.)
    static String field(String json, String name) {
        String start = "\"" + name + "\": \"";
        int at = json.indexOf(start);
        if (at < 0) return "";
        StringBuilder text = new StringBuilder();
        for (at += start.length(); at < json.length() && json.charAt(at) != '"'; ++at) {
            char c = json.charAt(at);
            if (c == '\\' && at + 1 < json.length()) {
                c = json.charAt(++at);
                if (c == 'u' && at + 4 < json.length()) {
                    try {
                        c = (char) Integer.parseInt(json.substring(at + 1, at + 5), 16);
                    } catch (NumberFormatException e) {
                        return "";
                    }
                    at += 4;
                } else if (c == 'n') c = '\n';
                else if (c == 't') c = '\t';
                else if (c == 'r') c = '\r';
                else if (c == 'b') c = '\b';
                else if (c == 'f') c = '\f';
            }
            text.append(c);
        }
        return text.toString();
    }
}
