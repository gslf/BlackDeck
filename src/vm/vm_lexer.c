/* BlackDeck - script engine: lexer.
 *
 * Turns the source text into tokens, one at a time (Vm.tok is the current
 * token, there is no look-ahead beyond it), and holds the compile error
 * reporting plus the small "accept / expect a token" helpers of the parser.
 *
 * After the first compile error every token reads as T_EOF, so all the
 * parser loops unwind by themselves without further checks.
 */
#include "vm/vm_i.h"

/* Keywords, in the order of the token types from T_FN on. */
static const char *const kw_names[] = {
    "fn", "end", "if", "then", "elif", "else", "while", "do", "for", "to", "step",
    "break", "continue", "return", "local", "and", "or", "not", "nil", "true", "false"
};

/* Reports a compile error (printf style) at the line of the current token.
 * Only the first error is kept; callers that know a better line overwrite
 * Vm.cerr_line afterwards. */
void vm_c_err(Vm *c, const char *fmt, ...)
{
    va_list ap;
    if (c->failed)
        return;
    va_start(ap, fmt);
    vsnprintf(c->cerr, sizeof c->cerr, fmt, ap);
    va_end(ap);
    c->failed = true;
    c->cerr_line = c->tok.line;
    c->tok.type = T_EOF;                      /* every parse loop stops at EOF */
}

/* Error for a statement keyword or the end of the file inside brackets,
 * reported at the line of the outermost open bracket. */
static void unclosed(Vm *c)
{
    vm_c_err(c, "')' or ']' is missing");
    c->cerr_line = c->paren_line;
}

/* Skips blanks and # comments. Inside brackets a line break is a blank too. */
static void skip_blanks(Vm *c)
{
    for (;;) {
        while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\r'))
            c->p++;
        if (c->p < c->end && *c->p == '#') {
            while (c->p < c->end && *c->p != '\n')
                c->p++;
        }
        if (c->p < c->end && *c->p == '\n' && c->paren > 0) {
            c->p++;
            c->line++;
            continue;
        }
        break;
    }
}

/* Rest of an identifier or keyword; its first character is already consumed. */
static void lex_word(Vm *c)
{
    Tok *t = &c->tok;
    while (c->p < c->end && (is_id0((unsigned char)*c->p) || is_dig((unsigned char)*c->p)))
        c->p++;
    t->len = (int)(c->p - t->start);
    t->type = T_ID;
    for (int i = 0; i < ARRAY_N(kw_names); i++) {
        if ((int)strlen(kw_names[i]) == t->len && !memcmp(kw_names[i], t->start, (size_t)t->len))
            t->type = T_FN + i;
    }
    /* a keyword that starts a statement cannot be inside brackets: the
     * closing bracket was forgotten on an earlier line */
    if (c->paren > 0 && t->type != T_ID && t->type < T_AND && t->type != T_THEN && t->type != T_DO &&
        t->type != T_TO && t->type != T_STEP)
        unclosed(c);
}

/* Rest of a number, decimal or 0x hex; `ch` is its first digit, already
 * consumed. Hex numbers use all 32 bits (0xFFFFFFFF is -1), decimal ones go
 * up to 2147483648 so that -2147483648 can be written. */
static void lex_number(Vm *c, int ch)
{
    Tok *t = &c->tok;
    uint32_t v = 0;
    bool hex = ch == '0' && c->p < c->end && (*c->p == 'x' || *c->p == 'X');
    bool over = false;
    if (hex) {
        int ndigits = 0;
        for (c->p++; c->p < c->end; c->p++, ndigits++) {
            int d = (unsigned char)*c->p;
            if (is_dig(d))
                d -= '0';
            else if ((d | 32) >= 'a' && (d | 32) <= 'f')      /* | 32: lower case */
                d = (d | 32) - 'a' + 10;
            else
                break;
            if (v >> 28)
                over = true;
            v = (v << 4) | (uint32_t)d;
        }
        if (!ndigits) {
            vm_c_err(c, "bad hex number");
            return;
        }
    } else {
        v = (uint32_t)(ch - '0');
        for (; c->p < c->end && is_dig((unsigned char)*c->p); c->p++) {
            uint32_t d = (uint32_t)(*c->p - '0');
            if (v > (0x80000000u - d) / 10)
                over = true;
            else
                v = v * 10 + d;
        }
    }
    if (over) {
        vm_c_err(c, "number too large");
        return;
    }
    t->len = (int)(c->p - t->start);
    t->type = T_INT;
    t->ival = (int32_t)v;
}

/* String literal; the opening quote is already consumed. The token is the
 * raw text between the quotes: escapes are decoded later, when the constant
 * is created. A string cannot span lines. */
static void lex_string(Vm *c)
{
    Tok *t = &c->tok;
    t->start = c->p;
    while (c->p < c->end && *c->p != '"' && *c->p != '\n') {
        if (*c->p == '\\' && c->p + 1 < c->end && c->p[1] != '\n')
            c->p++;
        c->p++;
    }
    if (c->p >= c->end || *c->p != '"') {
        vm_c_err(c, "string without closing \"");
        return;
    }
    t->len = (int)(c->p - t->start);
    c->p++;
    t->type = T_STR;
}

/* Character literal 'x' or '\n'; the opening quote is already consumed. It
 * is a number: the code of the character. */
static void lex_char(Vm *c)
{
    Tok *t = &c->tok;
    int v = -1;
    if (c->p < c->end && *c->p == '\\' && c->p + 1 < c->end) {
        v = esc_char((unsigned char)c->p[1]);
        c->p += 2;
    } else if (c->p < c->end && *c->p != '\n' && *c->p != '\'') {
        v = (unsigned char)*c->p++;
    }
    if (v < 0 || c->p >= c->end || *c->p != '\'') {
        vm_c_err(c, "bad character literal, use 'x'");
        return;
    }
    c->p++;
    t->len = (int)(c->p - t->start);
    t->type = T_INT;
    t->ival = v;
}

/* Operator or punctuation starting with `ch`, already consumed. */
static void lex_symbol(Vm *c, int ch)
{
    Tok *t = &c->tok;
    bool eq = c->p < c->end && *c->p == '=';  /* two-character operator: +=  ==  <=  != ... */
    switch (ch) {
    case '(':
    case '[':
        if (!c->paren++)
            c->paren_line = t->line;
        t->type = ch == '(' ? T_LP : T_LB;
        return;
    case ')':
        if (c->paren > 0)
            c->paren--;
        t->type = T_RP;
        return;
    case ']':
        if (c->paren > 0)
            c->paren--;
        t->type = T_RB;
        return;
    case ',':
        t->type = T_COMMA;
        return;
    case '+':
        t->type = eq ? T_PLUSEQ : T_PLUS;
        break;
    case '-':
        t->type = eq ? T_MINUSEQ : T_MINUS;
        break;
    case '*':
        t->type = eq ? T_STAREQ : T_STAR;
        break;
    case '/':
        t->type = eq ? T_SLASHEQ : T_SLASH;
        break;
    case '%':
        t->type = eq ? T_PCTEQ : T_PCT;
        break;
    case '=':
        t->type = eq ? T_EQ : T_ASSIGN;
        break;
    case '<':
        t->type = eq ? T_LE : T_LT;
        break;
    case '>':
        t->type = eq ? T_GE : T_GT;
        break;
    case '!':
        if (!eq) {
            vm_c_err(c, "unexpected '!' (use 'not' or '!=')");
            return;
        }
        t->type = T_NE;
        break;
    default:
        if (ch >= 0x20 && ch < 0x7F)
            vm_c_err(c, "unexpected character '%c'", ch);
        else
            vm_c_err(c, "unexpected character (code %d)", ch);
        return;
    }
    if (eq) {
        c->p++;
        t->len = 2;
    }
}

/* Reads the next token into Vm.tok. A line break and ';' both give T_NL. */
NOINLINE void vm_next(Vm *c)
{
    Tok *t = &c->tok;
    c->prevline = t->line;
    if (c->failed) {
        t->type = T_EOF;
        return;
    }
    skip_blanks(c);
    t->start = c->p;
    t->len = 0;
    t->line = c->line;
    t->ival = 0;
    if (c->p >= c->end) {
        t->type = T_EOF;
        if (c->paren > 0)
            unclosed(c);
        return;
    }
    int ch = (unsigned char)*c->p++;
    t->len = 1;
    if (ch == '\n') {
        t->type = T_NL;
        c->line++;
        return;
    }
    if (ch == ';') {
        t->type = T_NL;
        return;
    }
    if (is_id0(ch))
        lex_word(c);
    else if (is_dig(ch))
        lex_number(c, ch);
    else if (ch == '"')
        lex_string(c);
    else if (ch == '\'')
        lex_char(c);
    else
        lex_symbol(c, ch);
}

/* Text of the current token for an error message: 'token' in quotes (cut to
 * fit `buf`, n bytes, unprintable bytes shown as '?') or a description. */
const char *vm_tok_desc(Vm *c, char *buf, size_t n)
{
    Tok *t = &c->tok;
    if (t->type == T_EOF)
        return "end of file";
    if (t->type == T_NL)
        return "end of line";
    int l = MIN(t->len, (int)n - 3), i;       /* room for the two quotes and the NUL */
    buf[0] = '\'';
    for (i = 0; i < l; i++) {
        int ch = (unsigned char)t->start[i];
        buf[1 + i] = (ch >= 0x20 && ch < 0x7F) ? (char)ch : '?';
    }
    buf[1 + i] = '\'';
    buf[2 + i] = 0;
    return buf;
}

/* Error "expected <what>, found <current token>". */
NOINLINE void vm_err_expected(Vm *c, const char *what)
{
    char b[24];
    if (c->failed)
        return;
    if (c->paren > 0 && c->tok.line != c->paren_line) {
        vm_c_err(c, "expected %s, found %s - bracket open since line %d", what, vm_tok_desc(c, b, sizeof b),
                 c->paren_line);
    } else {
        vm_c_err(c, "expected %s, found %s", what, vm_tok_desc(c, b, sizeof b));
    }
}

/* If the current token has this type, consumes it and returns true. */
bool vm_accept(Vm *c, int type)
{
    if (c->tok.type != type)
        return false;
    vm_next(c);
    return true;
}

/* Like vm_accept(), but a different token is the error "expected <what>". */
bool vm_expect(Vm *c, int type, const char *what)
{
    if (c->tok.type == type) {
        vm_next(c);
        return true;
    }
    vm_err_expected(c, what);
    return false;
}

/* Consumes the `end` of the block that the keyword `what` opened at `line`.
 * At the end of the file the error points back to that line. */
NOINLINE void vm_expect_end(Vm *c, const char *what, int line)
{
    if (c->tok.type == T_END) {
        vm_next(c);
    } else if (c->tok.type == T_EOF && !c->failed) {
        vm_c_err(c, "'%s' at line %d has no 'end'", what, line);
        c->cerr_line = line;
    } else {
        vm_err_expected(c, "'end'");
    }
}

/* Copies the current identifier token to name[SC_NAME] and consumes it;
 * false (with the error "expected <what>") if it is not an identifier. */
bool vm_take_name(Vm *c, char *name, const char *what)
{
    if (c->tok.type != T_ID) {
        vm_err_expected(c, what);
        return false;
    }
    if (c->tok.len >= SC_NAME) {
        vm_c_err(c, "name too long (max %d letters)", SC_NAME - 1);
        return false;
    }
    memcpy(name, c->tok.start, (size_t)c->tok.len);
    name[c->tok.len] = 0;
    vm_next(c);
    return true;
}
