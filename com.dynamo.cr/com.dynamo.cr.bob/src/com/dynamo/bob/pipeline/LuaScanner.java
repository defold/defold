// Copyright 2020-2026 The Defold Foundation
// Copyright 2014-2020 King
// Copyright 2009-2014 Ragnar Svensson, Christian Murray
// Licensed under the Defold License version 1.0 (the "License"); you may not use
// this file except in compliance with the License.
//
// You may obtain a copy of the License, together with FAQs at
// https://www.defold.com/license
//
// Unless required by applicable law or agreed to in writing, software distributed
// under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
// CONDITIONS OF ANY KIND, either express or implied. See the License for the
// specific language governing permissions and limitations under the License.

package com.dynamo.bob.pipeline;

import com.dynamo.bob.pipeline.LuaScanner.Property.Status;
import com.dynamo.bob.pipeline.antlr.lua.LuaLexer;
import com.dynamo.bob.pipeline.antlr.lua.LuaParser;
import com.dynamo.bob.pipeline.antlr.lua.LuaParserBaseListener;
import com.dynamo.bob.util.TimeProfiler;
import com.dynamo.gameobject.proto.GameObject.PropertyType;
import org.antlr.v4.runtime.BaseErrorListener;
import org.antlr.v4.runtime.CharStream;
import org.antlr.v4.runtime.CharStreams;
import org.antlr.v4.runtime.CommonTokenStream;
import org.antlr.v4.runtime.ParserRuleContext;
import org.antlr.v4.runtime.RecognitionException;
import org.antlr.v4.runtime.Recognizer;
import org.antlr.v4.runtime.Token;
import org.antlr.v4.runtime.WritableToken;
import org.antlr.v4.runtime.tree.ErrorNode;
import org.antlr.v4.runtime.tree.ParseTree;
import org.antlr.v4.runtime.tree.ParseTreeWalker;
import org.antlr.v4.runtime.tree.TerminalNode;

import javax.vecmath.Quat4d;
import javax.vecmath.Vector3d;
import javax.vecmath.Vector4d;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.Reader;
import java.nio.ByteBuffer;
import java.nio.charset.CharacterCodingException;
import java.nio.charset.CodingErrorAction;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.Set;
import java.util.function.Predicate;
import java.util.regex.Pattern;
import java.util.stream.Collectors;

public class LuaScanner {

    /**
     * @param message     error message
     * @param startLine   error start line, 0-indexed
     * @param startColumn error start column, 0-indexed
     * @param endLine     error end line, 0-indexed
     * @param endColumn   error end column, 0-indexed
     */
    public record ParseError(String message,
                             int startLine,
                             int startColumn,
                             int endLine,
                             int endColumn) {
    }

    /**
     * @param success    if compilation succeeded and all properties are valid
     * @param errors     syntax errors and go.property declaration errors
     * @param modules    distinct list of dependencies
     * @param properties list of properties
     * @param code       result code
     */
    public record Result(boolean success,
                         List<ParseError> errors,
                         List<String> modules,
                         List<Property> properties,
                         String code) {
    }

    /**
     * @param status       always set
     * @param startLine    always set, 0-indexed
     * @param startColumn  always set, 0-indexed
     * @param endLine      always set, 0-indexed
     * @param endColumn    always set, 0-indexed
     * @param name         set if status != {@code INVALID_ARGS}
     * @param type         set if status == {@code OK}
     * @param value        set if status == {@code OK}
     * @param resourceKind set if property is a resource, resource kind, e.g. material, atlas etc.
     */
    public record Property(Status status,
                           int startLine,
                           int startColumn,
                           int endLine,
                           int endColumn,
                           String name,
                           PropertyType type,
                           Object value,
                           String resourceKind) {

        public enum Status {
            OK,
            INVALID_ARGS,
            INVALID_VALUE,
            INVALID_LOCATION
        }

        public boolean isResource() {
            return resourceKind != null;
        }
    }


    /**
     * This list of Lua libraries represent the Lua standard libraries as well
     * as other very commonly used libraries that are included in the Defold
     * version of Lua.
     * Third-party Lua modules from the Lua developer community may include
     * require() calls for these libraries and unless we exclude these require
     * calls the build will fail since bob will be looking for a corresponding
     * .lua module file
     */
    private static final Set<String> LUA_LIBRARIES = Set.of(
            "coroutine",
            "package",
            "string",
            "table",
            "math",
            "io",
            "os",
            "debug",
            "socket",           // LuaSocket
            "bit",              // LuaJIT+Lua addon
            "ffi",              // LuaJIT
            "jit"               // LuaJIT
    );


    private static final Set<String> LIFECYCLE_FUNCTIONS = Set.of(
            "init",
            "final",
            "update",
            "late_update",
            "fixed_update",
            "on_message",
            "on_input",
            "on_reload");

    public static Result parse(String code) {
        return parse(code, false);
    }

    public static Result parse(String code, boolean isDebug) {
        return parse(CharStreams.fromString(code), isDebug, DEFAULT_RESOURCE_KIND_PREDICATE);
    }

    public static Result parse(String code, boolean isDebug, Predicate<String> resourceKindPredicate) throws IOException {
        return parse(CharStreams.fromString(code), isDebug, resourceKindPredicate);
    }

    public static Result parse(Reader reader, boolean isDebug, Predicate<String> resourceKindPredicate) throws IOException {
        return parse(CharStreams.fromReader(reader), isDebug, resourceKindPredicate);
    }

    public static Result parse(CharStream charStream, boolean isDebug, Predicate<String> resourceKindPredicate) {
        TimeProfiler.start("Parse");

        var errors = new ArrayList<ParseError>();
        var errorListener = new ErrorListener(errors);
        // Using LinkedHashSet keeps insertion order while giving O(1) look‑ups
        var modules = new LinkedHashSet<String>();
        var properties = new ArrayList<Property>();

        // set up the lexer and parser
        // walk the generated parse tree from the
        // first Lua chunk
        var lexer = new LuaLexer(charStream);
        lexer.removeErrorListeners();
        lexer.addErrorListener(errorListener);
        var tokenStream = new CommonTokenStream(lexer);
        var tokenEditor = new TokenEditor();

        // Remove comments
        tokenStream.fill();
        for (Token token : tokenStream.getTokens()) {
            if (token.getChannel() == LuaLexer.COMMENTS) {
                int type = token.getType();
                if (type == LuaLexer.LINE_COMMENT) {
                    // Single line comment (might end with \n)
                    tokenEditor.replaceToken(token, token.getText().endsWith("\n") ? System.lineSeparator() : "");
                } else if (type == LuaLexer.COMMENT) {
                    // Multiline comment
                    if (isDebug) {
                        tokenEditor.replaceToken(token, NON_LINE_BREAKS.matcher(token.getText()).replaceAll(" "));
                    } else {
                        tokenEditor.replaceToken(token, System.lineSeparator().repeat(token.getText().split("\r\n|\r|\n").length - 1));
                    }
                }
            }
        }

        // parse code
        var parser = new LuaParser(tokenStream);
        parser.removeErrorListeners();
        parser.addErrorListener(errorListener);
        new ParseTreeWalker().walk(new ScannerListener(modules, tokenStream, errors, properties, tokenEditor, isDebug, resourceKindPredicate), parser.chunk());
        String resultCode = buildText(charStream, tokenStream.getTokens(), tokenEditor);

        var result = new Result(errors.isEmpty(), errors, List.copyOf(modules), properties, resultCode);
        TimeProfiler.stop();
        return result;
    }

    /** Validate the Lua 5.1 subset of the shared grammar before packaging source for that runtime. */
    public static List<ParseError> validateLua51(String source) {
        List<ParseError> errors = new ArrayList<>();
        ErrorListener errorListener = new ErrorListener(errors);
        LuaLexer lexer = new LuaLexer(CharStreams.fromString(source));
        lexer.removeErrorListeners();
        lexer.addErrorListener(errorListener);
        CommonTokenStream tokens = new CommonTokenStream(lexer);
        // "goto" is an ordinary identifier in Lua 5.1.
        tokens.fill();
        for (Token token : tokens.getTokens()) {
            if (token.getType() == LuaLexer.GOTO) {
                ((WritableToken) token).setType(LuaLexer.NAME);
            }
        }
        LuaParser parser = new LuaParser(tokens);
        parser.removeErrorListeners();
        parser.addErrorListener(errorListener);
        new ParseTreeWalker().walk(new LuaParserBaseListener() {
            private void unsupported(Token token) {
                errorListener.syntaxError(parser, token, token.getLine(), token.getCharPositionInLine(),
                        "Lua 5.1 does not support this syntax near '" + token.getText() + "'", null);
            }

            @Override
            public void enterAttrib(LuaParser.AttribContext ctx) {
                if (ctx.getChildCount() != 0) {
                    unsupported(ctx.getStart());
                }
            }

            @Override
            public void enterBlock(LuaParser.BlockContext ctx) {
                boolean afterBreak = false;
                LuaParser.StatContext previous = null;
                for (LuaParser.StatContext stat : ctx.stat()) {
                    if (stat.SEMICOLON() != null) {
                        if (previous == null || previous.SEMICOLON() != null) {
                            unsupported(stat.getStart());
                        }
                    } else {
                        if (afterBreak || (stat.variable() != null
                                && !(stat.variable() instanceof LuaParser.FunctioncallContext))) {
                            unsupported(stat.getStart());
                        }
                        afterBreak |= stat.breakstat() != null;
                    }
                    previous = stat;
                }
                if (afterBreak && ctx.retstat() != null) {
                    unsupported(ctx.retstat().getStart());
                }
            }

            @Override
            public void visitTerminal(TerminalNode node) {
                Token token = node.getSymbol();
                int type = token.getType();
                if (type == LuaLexer.BITAND || type == LuaLexer.BITOR || type == LuaLexer.BITNOT
                        || type == LuaLexer.BITSHL || type == LuaLexer.BITSHR
                        || type == LuaLexer.DIVFLOOR || type == LuaLexer.DCOLON) {
                    unsupported(token);
                } else if (type == LuaLexer.HEX_FLOAT) {
                    // Lua 5.1's numeral scanner accepts unsigned hex exponents, but not hex fractions or signs.
                    if (token.getText().contains(".") || token.getText().matches(".*[pP][+-].*")) {
                        unsupported(token);
                    }
                } else if (type == LuaLexer.NORMALSTRING || type == LuaLexer.CHARSTRING) {
                    String text = token.getText();
                    for (int i = 1; i < text.length() - 1; i++) {
                        char c = text.charAt(i);
                        if (c == '\\') {
                            i++;
                            if (text.charAt(i) == '\r' && text.charAt(i + 1) == '\n') {
                                i++;
                            }
                        } else if (c == '\r' || c == '\n') {
                            unsupported(token);
                            break;
                        }
                    }
                }
            }
        }, parser.chunk());
        return List.copyOf(errors);
    }

    private static class ErrorListener extends BaseErrorListener {
        private final List<ParseError> errors;

        public ErrorListener(List<ParseError> errors) {
            this.errors = errors;
        }

        @Override
        public void syntaxError(Recognizer<?, ?> recognizer, Object offendingSymbol, int line, int charPositionInLine, String msg, RecognitionException e) {
            var length = offendingSymbol instanceof Token token ? token.getText().length() : 1;
            errors.add(new ParseError(msg, line - 1, charPositionInLine, line - 1, charPositionInLine + length));
        }
    }

    private LuaScanner() {
    }

    private static final Predicate<String> DEFAULT_RESOURCE_KIND_PREDICATE = resourceKind -> true;

    private static final Pattern NON_LINE_BREAKS = Pattern.compile("[^\r\n]");

    private static class ScannerListener extends LuaParserBaseListener {

        private final LinkedHashSet<String> modules;
        private final CommonTokenStream tokenStream;
        private final ArrayList<ParseError> errors;
        private final ArrayList<Property> properties;
        private final TokenEditor tokenEditor;
        private final boolean isDebug;
        private final Predicate<String> resourceKindPredicate;

        // These vars are modified during the walk
        int nestingDepth = 0;
        boolean encounteredError = false;

        public ScannerListener(LinkedHashSet<String> modules, CommonTokenStream tokenStream, ArrayList<ParseError> errors, ArrayList<Property> properties, TokenEditor tokenEditor, boolean isDebug, Predicate<String> resourceKindPredicate) {
            this.modules = modules;
            this.tokenStream = tokenStream;
            this.errors = errors;
            this.properties = properties;
            this.tokenEditor = tokenEditor;
            this.isDebug = isDebug;
            this.resourceKindPredicate = resourceKindPredicate;
        }

        /**
         * Callback from ANTLR when a function call is entered. We use this to grab all
         * require() calls and all go.property() calls.
         */
        @Override
        public void enterFunctioncall(LuaParser.FunctioncallContext ctx) {
            if (encounteredError) {
                return;
            }
            var varCtx = ctx.variable();
            var fnDesc = functionDescriptor(varCtx);

            if (fnDesc.functionName == null) {
                return;
            }

            if (fnDesc.is("require", null) || fnDesc.is("require", "_G")) {
                String module = getFirstStringArg(ctx.nameAndArgs().args());
                // ignore Lua+LuaJIT standard libraries + Defold additions such as LuaSocket
                if (module != null && !LUA_LIBRARIES.contains(module)) {
                    modules.add(module);      // LinkedHashSet prevents duplicates in O(1)
                }
            } else if (fnDesc.is("property", "go")) {
                var argsCtx = ctx.nameAndArgs().args();
                ParserRuleContext paramsContext = argsCtx;
                var propertyName = getFirstStringArg(argsCtx);
                var tokens = getTokens(tokenStream, ctx, Token.DEFAULT_CHANNEL);
                var startLine = tokens.getFirst().getLine() - 1;
                var startColumn = tokens.getFirst().getCharPositionInLine();
                var endLine = tokens.getLast().getLine() - 1;
                var endColumn = tokens.getLast().getCharPositionInLine() + tokens.getLast().getText().length();

                Property property;
                if (propertyName == null || propertyName.isEmpty()) {
                    property = new Property(Status.INVALID_ARGS, startLine, startColumn, endLine, endColumn, null, null, null, null);
                    errors.add(new ParseError("invalid go.property args", startLine, startColumn, endLine, endColumn));
                } else {
                    var parseResult = parsePropertyValue(tokenStream, argsCtx, resourceKindPredicate);
                    switch (parseResult) {
                        case InvalidSyntax ignored -> {
                            property = new Property(Status.INVALID_VALUE, startLine, startColumn, endLine, endColumn, propertyName, null, null, null);
                        }
                        case InvalidValue invalidValue -> {
                            property = new Property(Status.INVALID_VALUE, startLine, startColumn, endLine, endColumn, propertyName, null, null, null);
                            errors.add(new ParseError(invalidValue.message, startLine, startColumn, endLine, endColumn));
                        }
                        case Success success -> {
                            paramsContext = success.resultContext;
                            // Only allow go.property as a standalone top‑level statement
                            // Top-level statements have nesting depth 4: chunk -> block -> stat -> variable
                            if (nestingDepth != 4) {
                                property = new Property(Status.INVALID_LOCATION, startLine, startColumn, endLine, endColumn, propertyName, success.type, success.value, success.resourceKind);
                                errors.add(new ParseError("go.property declaration should be a top-level statement", startLine, startColumn, endLine, endColumn));
                            } else {
                                property = new Property(Status.OK, startLine, startColumn, endLine, endColumn, propertyName, success.type, success.value, success.resourceKind);
                            }
                        }
                    }
                }
                properties.add(property);

                // strip property from code
                // keep tokens for hash() in debug build
                // see https://github.com/defold/defold/issues/7422
                if (isDebug && !property.isResource() && property.type == PropertyType.PROPERTY_TYPE_HASH) {
                    tokens.removeAll(getTokens(tokenStream, paramsContext));
                }
                removeTokens(tokenEditor, tokenStream, tokens, isDebug);
            }
        }

        /**
         * Callback from ANTLR when a function is entered. We use this to grab and remove
         * all empty lifecycle functions.
         */
        @Override
        public void enterFunctionstat(LuaParser.FunctionstatContext ctx) {
            LuaParser.FuncnameContext funcNameCtx = ctx.funcname();
            TerminalNode funcName = funcNameCtx.NAME(1);
            TerminalNode objName = null;
            if (funcName == null) {
                funcName = funcNameCtx.NAME(0);
                if (funcName == null) {
                    return;
                }
            } else {
                objName = funcNameCtx.NAME(0);
            }
            if (objName == null || objName.getText().equals("_G")) {
                if (LIFECYCLE_FUNCTIONS.contains(funcName.getText())) {
                    LuaParser.BlockContext blockCtx = ctx.funcbody().block();
                    if (blockCtx != null && blockCtx.stat().isEmpty() && blockCtx.retstat() == null) {
                        List<Token> tokens = getTokens(tokenStream, ctx, Token.DEFAULT_CHANNEL);
                        removeTokens(tokenEditor, tokenStream, tokens, isDebug);
                    }
                }
            }
        }

        @Override
        public void enterEveryRule(ParserRuleContext ctx) {
            nestingDepth++;
        }

        @Override
        public void exitEveryRule(ParserRuleContext ctx) {
            nestingDepth--;
        }

        @Override
        public void visitErrorNode(ErrorNode node) {
            encounteredError = true;
        }
    }

    // get all tokens spanning a context and belonging to a specific channel
    private static List<Token> getTokens(CommonTokenStream tokenStream, ParserRuleContext ctx, int channel) {
        List<Token> tokens = getTokens(tokenStream, ctx);
        if (tokens == null) {
            return new ArrayList<>();
        }
        return tokens.stream().filter(t -> t.getChannel() == channel).collect(Collectors.toList());
    }

    // get all tokens spanning a context
    private static List<Token> getTokens(CommonTokenStream tokenStream, ParserRuleContext ctx) {
        Token startToken = ctx.getStart();
        Token stopToken = ctx.getStop();
        return tokenStream.getTokens(startToken.getTokenIndex(), stopToken.getTokenIndex());
    }

    // replace the token with an empty string
    private static void removeTokens(TokenEditor tokenEditor, CommonTokenStream tokenStream, List<Token> tokens, boolean isDebug) {
        if (tokens.isEmpty()) {
            return;
        }
        int rangeStartIndex = tokens.getFirst().getTokenIndex();
        int rangeStopIndex = rangeStartIndex;
        int rangeLength = tokens.getFirst().getText().length();
        for (int i = 1; i < tokens.size(); i++) {
            Token token = tokens.get(i);
            int tokenIndex = token.getTokenIndex();
            if (tokenIndex == rangeStopIndex + 1) {
                rangeStopIndex = tokenIndex;
                rangeLength += token.getText().length();
            } else {
                removeTokenRange(tokenEditor, rangeStartIndex, rangeStopIndex, rangeLength, isDebug);
                rangeStartIndex = tokenIndex;
                rangeStopIndex = tokenIndex;
                rangeLength = token.getText().length();
            }
        }
        removeTokenRange(tokenEditor, rangeStartIndex, rangeStopIndex, rangeLength, isDebug);

        int lastTokenIndex = tokens.getLast().getTokenIndex();
        int nextTokenIndex = lastTokenIndex + 1;
        Token token = tokenStream.get(nextTokenIndex);
        while (token != null && token.getType() == LuaLexer.WS) {
            token = tokenStream.get(token.getTokenIndex() + 1);
        }

        // We use this to remove semicolon statements in the end of line;
        // The semicolon may cause problems if it is at the end of a go.property call
        // as it will be removed after it has been parsed.
        if (token != null && token.getType() == LuaLexer.SEMICOLON) {
            removeToken(tokenEditor, token, isDebug);
        }
    }

    private static void removeTokenRange(TokenEditor tokenEditor, int startTokenIndex, int stopTokenIndex, int length, boolean isDebug) {
        tokenEditor.replaceRange(startTokenIndex, stopTokenIndex, isDebug ? " ".repeat(length) : "");
    }

    private static void removeToken(TokenEditor tokenEditor, Token token, boolean isDebug) {
        tokenEditor.replaceRange(token.getTokenIndex(), token.getTokenIndex(), isDebug ? " ".repeat(token.getText().length()) : "");
    }

    private record RangeEdit(int startIndex, int stopIndex, String replacement) {
    }

    private static final class TokenEditor {
        private final ArrayList<RangeEdit> edits = new ArrayList<>();

        void replaceToken(Token token, String replacement) {
            replaceRange(token.getTokenIndex(), token.getTokenIndex(), replacement);
        }

        void replaceRange(int startIndex, int stopIndex, String replacement) {
            edits.add(new RangeEdit(startIndex, stopIndex, replacement));
        }

        List<RangeEdit> all() {
            return edits;
        }
    }

    private static String buildText(CharStream charStream, List<Token> tokens, TokenEditor tokenEditor) {
        List<RangeEdit> ranges = tokenEditor.all();
        ranges.sort((a, b) -> Integer.compare(a.startIndex(), b.startIndex()));

        int initialCapacity = Math.max(0, charStream.size());
        StringBuilder builder = new StringBuilder(initialCapacity);

        int rangeIndex = 0;
        RangeEdit currentRange = rangeIndex < ranges.size() ? ranges.get(rangeIndex) : null;
        for (int i = 0; i < tokens.size(); i++) {
            if (currentRange != null && i == currentRange.startIndex()) {
                builder.append(currentRange.replacement());
                i = currentRange.stopIndex();
                rangeIndex++;
                currentRange = rangeIndex < ranges.size() ? ranges.get(rangeIndex) : null;
                continue;
            }
            Token token = tokens.get(i);
            if (token.getType() != Token.EOF) {
                builder.append(token.getText());
            }
        }
        return builder.toString();
    }

    private static final Map<Integer, String> QUOTES = Map.of(
            LuaParser.NORMALSTRING, "\"",
            LuaParser.CHARSTRING, "'"
    );

    // returns a string literal argument, or fallback if no arguments were provided, or null if the first argument
    // is not a string literal
    private static String getFirstStringLiteralArg(LuaParser.ArgsContext argsCtx, String fallback) {
        if (argsCtx == null) {
            return fallback;
        }
        ParserRuleContext firstCtx = argsCtx.getRuleContext(ParserRuleContext.class, 0);
        if (firstCtx == null) {
            return fallback;
        }

        if (firstCtx.getRuleIndex() == LuaParser.RULE_explist) {
            firstCtx = ((LuaParser.ExplistContext) firstCtx).exp(0).getRuleContext(ParserRuleContext.class, 0);
        }
        if (firstCtx.getRuleIndex() != LuaParser.RULE_lstring) {
            return null;
        }
        Token initialToken = firstCtx.getStart();
        return initialToken.getText().replace(QUOTES.getOrDefault(initialToken.getType(), ""), "");
    }

    // returns first function argument only if it's a string, otherwise null
    private static String getFirstStringArg(LuaParser.ArgsContext argsCtx) {
        return getFirstStringLiteralArg(argsCtx, null);
    }

    private static ParserRuleContext getStringLiteralContext(LuaParser.ExpContext expCtx) {
        if (expCtx == null || expCtx.getChildCount() != 1) {
            return null;
        }
        ParserRuleContext firstCtx = expCtx.getRuleContext(ParserRuleContext.class, 0);
        if (firstCtx == null || firstCtx.getRuleIndex() != LuaParser.RULE_lstring) {
            return null;
        }
        return firstCtx;
    }

    private static String decodeLuaStringLiteral(Token token) {
        String text = token.getText();
        int type = token.getType();
        if (type == LuaParser.LONGSTRING) {
            // Lua long strings can use matching delimiter levels, e.g. [[...]] or [=[...]=].
            // The second '[' marks the end of the opening delimiter; remove the same length
            // from both sides to keep only the payload.
            int delimiterEnd = text.indexOf('[', 1);
            if (delimiterEnd == -1) {
                return null;
            }
            int delimiterLength = delimiterEnd + 1;
            String value = text.substring(delimiterLength, text.length() - delimiterLength);
            // Lua ignores the first newline in a long string. This makes [[\nfoo]] decode to
            // "foo", not "\nfoo", and matches how multi-line script literals behave at runtime.
            if (value.startsWith("\r\n")) {
                value = value.substring(2);
            } else if (value.startsWith("\n") || value.startsWith("\r")) {
                value = value.substring(1);
            }
            return value;
        }
        if (type != LuaParser.NORMALSTRING && type != LuaParser.CHARSTRING) {
            return null;
        }

        String value = text.substring(1, text.length() - 1);
        ByteArrayOutputStream bytes = new ByteArrayOutputStream(value.length());
        for (int i = 0; i < value.length(); ++i) {
            char c = value.charAt(i);
            if (c != '\\') {
                int codePoint = value.codePointAt(i);
                appendUtf8(bytes, codePoint);
                if (Character.isSupplementaryCodePoint(codePoint)) {
                    ++i;
                }
                continue;
            }

            // The lexer already accepted this as an escape sequence, but keep the decoder
            // defensive since it operates on raw token text.
            if (++i >= value.length()) {
                return null;
            }
            c = value.charAt(i);
            switch (c) {
                // Named escapes are Lua's one-character control escapes.
                case 'a' -> bytes.write(0x07);
                case 'b' -> bytes.write('\b');
                case 'f' -> bytes.write('\f');
                case 'n', '\n' -> bytes.write('\n');
                case 'r' -> bytes.write('\r');
                case 't' -> bytes.write('\t');
                case 'v' -> bytes.write(0x0b);
                case 'z' -> {
                    // \z consumes all following whitespace, including newlines. Lua uses this to
                    // let long source literals wrap without adding whitespace to the string value.
                    while (i + 1 < value.length() && Character.isWhitespace(value.charAt(i + 1))) {
                        ++i;
                    }
                }
                // Quotes and backslash can be escaped to include the literal character.
                case '"', '\'', '\\' -> bytes.write(c);
                case '\r' -> {
                    // A backslash followed by a physical newline is a line continuation. Normalize
                    // CRLF and CR to '\n' to match Lua's line-ending handling.
                    if (i + 1 < value.length() && value.charAt(i + 1) == '\n') {
                        ++i;
                    }
                    bytes.write('\n');
                }
                case 'x' -> {
                    // Hex byte escapes are exactly two hex digits: \xXX.
                    if (i + 2 >= value.length()) {
                        return null;
                    }
                    String hex = value.substring(i + 1, i + 3);
                    try {
                        bytes.write(Integer.parseInt(hex, 16));
                    } catch (NumberFormatException e) {
                        return null;
                    }
                    i += 2;
                }
                case 'u' -> {
                    // UTF-8 code point escapes use Lua 5.3 syntax: \\u{X...}. Lua inserts the
                    // code point as its UTF-8 bytes, so add those bytes before final decoding.
                    if (i + 1 >= value.length() || value.charAt(i + 1) != '{') {
                        return null;
                    }
                    int end = value.indexOf('}', i + 2);
                    if (end == -1) {
                        return null;
                    }
                    try {
                        appendUtf8(bytes, Integer.parseInt(value.substring(i + 2, end), 16));
                    } catch (IllegalArgumentException e) {
                        return null;
                    }
                    i = end;
                }
                default -> {
                    if (Character.isDigit(c)) {
                        // Decimal byte escapes are one to three decimal digits and must fit in
                        // an unsigned byte. We consume at most three digits, as Lua does.
                        int start = i;
                        int end = i + 1;
                        while (end < value.length() && end - start < 3 && Character.isDigit(value.charAt(end))) {
                            ++end;
                        }
                        try {
                            int decimal = Integer.parseInt(value.substring(start, end));
                            if (decimal > 255) {
                                return null;
                            }
                            bytes.write(decimal);
                        } catch (NumberFormatException e) {
                            return null;
                        }
                        i = end - 1;
                    } else {
                        return null;
                    }
                }
            }
        }
        return decodeUtf8(bytes);
    }

    private static void appendUtf8(ByteArrayOutputStream bytes, int codePoint) {
        byte[] encoded = new String(Character.toChars(codePoint)).getBytes(StandardCharsets.UTF_8);
        bytes.writeBytes(encoded);
    }

    private static String decodeUtf8(ByteArrayOutputStream bytes) {
        try {
            return StandardCharsets.UTF_8.newDecoder()
                    .onMalformedInput(CodingErrorAction.REPORT)
                    .onUnmappableCharacter(CodingErrorAction.REPORT)
                    .decode(ByteBuffer.wrap(bytes.toByteArray()))
                    .toString();
        } catch (CharacterCodingException e) {
            return null;
        }
    }

    private static List<String> getAllStringArgs(LuaParser.ArgsContext argsCtx) {
        if (argsCtx == null) {
            return null;
        }

        ParserRuleContext firstCtx = argsCtx.getRuleContext(ParserRuleContext.class, 0);
        if (firstCtx == null) {
            return null;
        }

        List<String> stringArgs = new ArrayList<>();

        // Check if firstCtx is an explist
        if (firstCtx.getRuleIndex() == LuaParser.RULE_explist) {
            LuaParser.ExplistContext explistCtx = (LuaParser.ExplistContext) firstCtx;

            // Iterate through each expression in the explist
            for (LuaParser.ExpContext expCtx : explistCtx.exp()) {
                ParserRuleContext expChildCtx = expCtx.getRuleContext(ParserRuleContext.class, 0);

                if (expChildCtx != null) {
                    if (expChildCtx.getRuleIndex() == LuaParser.RULE_lstring) {
                        Token token = expChildCtx.getStart();
                        String stringArg = token.getText().replace(QUOTES.getOrDefault(token.getType(), ""), "");
                        stringArgs.add(stringArg);
                    } else if (expChildCtx instanceof LuaParser.FunctioncallContext) {
                        LuaParser.FunctioncallContext fnCtx = ((LuaParser.FunctioncallContext) expChildCtx);
                        String firstString = getFirstStringArg(fnCtx.nameAndArgs().args());
                        stringArgs.add(firstString);
                    }
                } else {
                    stringArgs.add(null);
                }
            }
        }

        return stringArgs;
    }

    private static boolean containsErrorNode(ParseTree tree) {
        if (tree instanceof ErrorNode) {
            return true;
        }
        for (int i = 0; i < tree.getChildCount(); i++) {
            if (containsErrorNode(tree.getChild(i))) {
                return true;
            }
        }
        return false;
    }

    private static LuaParser.NumberContext getNumberContext(LuaParser.ExpContext expCtx) {
        LuaParser.NumberContext num = expCtx.number();
        if (num != null) {
            return num;
        }
        LuaParser.ExpContext unaryExp = expCtx.exp(0);
        if (unaryExp != null && expCtx.getStart().getType() == LuaParser.MINUS) {
            return unaryExp.number();
        }
        return null;
    }

    private static double parseLuaNumber(String text, int tokenType) {
        if (tokenType == LuaParser.HEX) {
            return Double.parseDouble(text + "p0");
        } else if (tokenType == LuaParser.HEX_FLOAT && text.indexOf('p') == -1 && text.indexOf('P') == -1) {
            return Double.parseDouble(text + "p0");
        } else {
            return Double.parseDouble(text);
        }
    }

    // returns InvalidValue if parsing fails and fills double[] if successful.
    private static InvalidValue getNumArgs(LuaParser.ArgsContext argsCtx, double[] resultArgs) {
        LuaParser.ExplistContext expListCtx = argsCtx.explist();
        // no values for example vmath.vector3()
        if (expListCtx != null) {
            List<LuaParser.ExpContext> args = expListCtx.exp();
            int count = 0;
            for (LuaParser.ExpContext val : args) {
                LuaParser.NumberContext num = getNumberContext(val);
                if (num != null) {
                    if (count >= resultArgs.length) {
                        return new InvalidValue("wrong number of numeric arguments");
                    }
                    try {
                        resultArgs[count] = parseLuaNumber(val.getText(), num.getStart().getType());
                    }
                    catch (NumberFormatException e) {
                        return new InvalidValue("wrong number format: '" + val.getText() + "'");
                    }
                    count++;
                } else {
                    // the value isn't a number
                    return new InvalidValue("invalid numeric argument: '" + val.getText() + "'");
                }

            }
            // one value for example vmath.vector3(1), is valid, and all the values should be filled
            if (count == 1) {
                for (int i = count; i < resultArgs.length; i++) {
                    resultArgs[i] = resultArgs[0];
                }
            } else {
                if (count != resultArgs.length) {
                    return new InvalidValue("wrong number of numeric arguments");
                }
            }
        }
        return null;
    }

    private record FunctionDescriptor(String objectName, String functionName) {
        public boolean is(String functionName, String objectName) {
            return Objects.equals(functionName, this.functionName) && Objects.equals(objectName, this.objectName);
        }

        public boolean isObject(String objectName) {
            return Objects.equals(objectName, this.objectName);
        }

        public boolean isName(String functionName) {
            return Objects.equals(functionName, this.functionName);
        }
    }

    private static FunctionDescriptor functionDescriptor(LuaParser.VariableContext variableCtx) {
        // simple function call, like `require()`
        String varName = null;
        if (variableCtx instanceof LuaParser.NamedvariableContext) {
            varName = ((LuaParser.NamedvariableContext) variableCtx).NAME().getText();
        }

        // indexed function call, like `_G.require()` or `go.property()` where
        // `objectName` is `go` and `indexName` is `property`
        String indexName = null;
        String objectName = null;
        if (variableCtx instanceof LuaParser.IndexContext) {
            LuaParser.IndexContext indexVariableCtx = (LuaParser.IndexContext) variableCtx;
            TerminalNode nameNode = indexVariableCtx.NAME();
            if (nameNode != null) {
                indexName = nameNode.getText();
            }
            objectName = indexVariableCtx.variable().getText();
        }
        var functionName = (indexName == null) ? varName : indexName;
        return new FunctionDescriptor(objectName, functionName);
    }

    private sealed interface ParsePropertyResult permits InvalidSyntax, InvalidValue, Success {
    }

    private record InvalidSyntax() implements ParsePropertyResult {
    }

    private record InvalidValue(String message) implements ParsePropertyResult {
    }

    private record Success(ParserRuleContext resultContext,
                           PropertyType type,
                           Object value,
                           String resourceKind) implements ParsePropertyResult {
        public Success(ParserRuleContext resultContext, PropertyType type, Object value) {
            this(resultContext, type, value, null);
        }
    }

    private static ParsePropertyResult parsePropertyValue(CommonTokenStream tokenStream, LuaParser.ArgsContext argsCtx, Predicate<String> resourceKindPredicate) {
        if (containsErrorNode(argsCtx)) {
            return new InvalidSyntax();
        }
        List<LuaParser.ExpContext> expCtxList = ((LuaParser.ExplistContext) argsCtx.getRuleContext(ParserRuleContext.class, 0)).exp();
        // go.property(name, value) should have a value and only one value
        if (expCtxList.size() == 2) {
            LuaParser.ExpContext expCtx = expCtxList.get(1);
            Token initialToken = expCtx.getStart();
            int type = initialToken.getType();
            // for negative numbers we should take token #2
            if (type == LuaParser.MINUS) {
                List<Token> tokens = getTokens(tokenStream, expCtx, Token.DEFAULT_CHANNEL);
                if (tokens.size() > 1) {
                    initialToken = tokens.get(1);
                    type = initialToken.getType();
                }
            }
            if (type == LuaParser.INT || type == LuaParser.HEX || type == LuaParser.FLOAT || type == LuaParser.HEX_FLOAT) {
                try {
                    return new Success(expCtx, PropertyType.PROPERTY_TYPE_NUMBER, parseLuaNumber(expCtx.getText(), type));
                }
                catch (NumberFormatException e) {
                    return new InvalidValue("wrong number format: '" + expCtx.getText() +"'");
                }
            } else if (type == LuaParser.FALSE || type == LuaParser.TRUE) {
                return new Success(expCtx, PropertyType.PROPERTY_TYPE_BOOLEAN, Boolean.parseBoolean(initialToken.getText()));
            } else if (type == LuaParser.NORMALSTRING || type == LuaParser.CHARSTRING || type == LuaParser.LONGSTRING) {
                ParserRuleContext stringCtx = getStringLiteralContext(expCtx);
                if (stringCtx == null) {
                    return new InvalidValue("unexpected argument");
                }
                String value = decodeLuaStringLiteral(initialToken);
                if (value == null) {
                    return new InvalidValue("invalid string literal");
                }
                if (value.indexOf('\0') != -1) {
                    return new InvalidValue("string properties cannot contain NUL bytes");
                }
                return new Success(stringCtx, PropertyType.PROPERTY_TYPE_TEXT, value);
            } else if (type == LuaParser.NAME) {
                LuaParser.VariableContext varCtx = expCtx.variable();
                // function expected
                if (!(varCtx instanceof LuaParser.FunctioncallContext ctx)) {
                    return new InvalidValue("expecting a function");
                }
                FunctionDescriptor fnDesc = functionDescriptor(ctx.variable());
                if (fnDesc.functionName == null) {
                    return new InvalidValue("expecting named function");
                }
                if (fnDesc.isObject("vmath")) {
                    if (fnDesc.isName("vector3")) {
                        Vector3d v = new Vector3d();
                        double[] resultArgs = new double[3];
                        var invalidValue = getNumArgs(ctx.nameAndArgs().args(), resultArgs);
                        if (invalidValue != null) {
                            return invalidValue;
                        }
                        v.set(resultArgs);
                        return new Success(ctx, PropertyType.PROPERTY_TYPE_VECTOR3, v);
                    } else if (fnDesc.isName("vector4")) {
                        Vector4d v = new Vector4d();
                        double[] resultArgs = new double[4];
                        var invalidValue = getNumArgs(ctx.nameAndArgs().args(), resultArgs);
                        if (invalidValue != null) {
                            return invalidValue;
                        }
                        v.set(resultArgs);
                        return new Success(ctx, PropertyType.PROPERTY_TYPE_VECTOR4, v);
                    } else if (fnDesc.isName("quat")) {
                        Quat4d q = new Quat4d();
                        double[] resultArgs = new double[4];
                        var invalidValue = getNumArgs(ctx.nameAndArgs().args(), resultArgs);
                        if (invalidValue != null) {
                            return invalidValue;
                        }
                        q.set(resultArgs);
                        return new Success(ctx, PropertyType.PROPERTY_TYPE_QUAT, q);
                    } else {
                        return new InvalidValue("unexpected vmath function");
                    }
                } else if (fnDesc.isObject("resource")) {
                    var firstStrArg = getFirstStringLiteralArg(ctx.nameAndArgs().args(), "");
                    if (firstStrArg == null) {
                        return new InvalidValue("expected a string literal resource argument");
                    }
                    String resourceKind = fnDesc.functionName;
                    if (resourceKindPredicate.test(resourceKind)) {
                        return new Success(ctx, PropertyType.PROPERTY_TYPE_HASH, firstStrArg, resourceKind);
                    } else {
                        return new InvalidValue("invalid resource kind: " + resourceKind);
                    }
                } else if (fnDesc.is("hash", null) || fnDesc.is("hash", "_G")) {
                    var firstStrArg = getFirstStringArg(ctx.nameAndArgs().args());
                    if (firstStrArg != null) {
                        return new Success(ctx, PropertyType.PROPERTY_TYPE_HASH, firstStrArg);
                    } else {
                        return new InvalidValue("hash requires an argument");
                    }
                } else if (fnDesc.is("url", "msg")) {
                    List<String> allArgs = getAllStringArgs(ctx.nameAndArgs().args());
                    String result;
                    if (allArgs == null || allArgs.isEmpty()) {
                        result = "";
                    } else {
                        if (allArgs.contains(null)) {
                            return new InvalidValue("`nil` can't be used in `go.property(msg.url(_))`");
                        }
                        if (allArgs.size() == 1) {
                            result = allArgs.get(0);
                        } else {
                            if (allArgs.size() != 3) {
                                return new InvalidValue("The URL may have only one or three strings in it");
                            }
                            result = allArgs.get(0) + ":" + allArgs.get(1) + "#" + allArgs.get(2);
                        }
                    }
                    return new Success(ctx, PropertyType.PROPERTY_TYPE_URL, result);
                } else {
                    return new InvalidValue("unexpected function");
                }
            } else {
                return new InvalidValue("unexpected argument");
            }
        } else {
            return new InvalidValue("2 arguments expected");
        }
    }
}
