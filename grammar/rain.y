%{
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
int yylex(void);
void yyerror(const char *s);
%}

%define lr.type ielr
%expect 0

%union {
    struct {
        const char *ptr;
        size_t len;
    } span;
}

%token KW_MODULE KW_IMPORT KW_PUB KW_VALUE KW_LINEAR KW_ARENA
%token KW_STRUCT KW_ENUM KW_CONST KW_EXTERN KW_EXPORT KW_FN KW_TEST KW_LET KW_VAR
%token KW_TRAIT KW_IMPL KW_FOR KW_IN KW_DERIVE
%token KW_IF KW_ELSE KW_WHILE KW_BREAK KW_CONTINUE KW_MATCH KW_RETURN
%token KW_TRY KW_WITH KW_CLOSE KW_DEFER KW_ERRDEFER
%token KW_WHEN KW_COWN KW_RETRY KW_YIELD KW_ISOLATE KW_HANDLE KW_SCOPE KW_SPAWN
%token KW_READ KW_INOUT KW_TAKE KW_OK KW_ERR KW_TRUE KW_FALSE
%token KW_AND KW_OR KW_NOT KW_SCALAR_UPPER
%token UPPER_IDENT INT_LIT FLOAT_LIT CHAR_LIT
%token <span> LOWER_IDENT STR_LIT
%token ARROW FAT_ARROW EQEQ BANGEQ LE GE UNDERSCORE DOTDOT
%token PLUS_WRAP MINUS_WRAP STAR_WRAP
%token PLUSEQ MINUSEQ PLUS_WRAP_EQ MINUS_WRAP_EQ SHL SHR
%token ILLEGAL

%left KW_OR
%left KW_AND
%nonassoc EQEQ BANGEQ '<' '>' LE GE
%left '|'
%left '^'
%left '&'
%left SHL SHR
%left '+' '-' PLUS_WRAP MINUS_WRAP
%left '*' '/' '%' STAR_WRAP

%%

program
    : opt_module import_list decl_list
    ;

opt_module
    :
    | KW_MODULE UPPER_IDENT
    ;

import_list
    :
    | import_list KW_IMPORT import_path
    ;

import_path
    : UPPER_IDENT
    | import_prefix UPPER_IDENT
    ;

import_prefix
    : LOWER_IDENT '.'
    | import_prefix LOWER_IDENT '.'
    ;

decl_list
    : decl
    | decl_list decl
    ;

decl
    : opt_pub struct_decl
    | opt_pub enum_decl
    | derive_clause opt_pub struct_decl
    | derive_clause opt_pub enum_decl
    | KW_PUB derive_clause struct_decl
    | KW_PUB derive_clause enum_decl
    | opt_pub const_decl
    | opt_pub trait_decl
    | impl_decl
    | opt_pub fn_decl
    | KW_EXPORT fn_decl
    | opt_pub KW_EXTERN fn_sig
    | test_decl
    ;

derive_clause
    : KW_DERIVE '(' derive_list ')'
    ;

derive_list
    : UPPER_IDENT
    | derive_list ',' UPPER_IDENT
    ;

trait_decl
    : KW_TRAIT UPPER_IDENT '{' trait_fn_list '}'
    ;

trait_fn_list
    : fn_sig
    | trait_fn_list fn_sig
    ;

impl_decl
    : KW_IMPL UPPER_IDENT KW_FOR type_expr '{' impl_fn_list '}'
    ;

impl_fn_list
    : fn_decl
    | impl_fn_list fn_decl
    ;

const_decl
    : KW_CONST UPPER_IDENT ':' type_expr '=' expr
    | KW_CONST LOWER_IDENT ':' type_expr '=' expr
    ;

test_decl
    : KW_TEST STR_LIT block
    ;

opt_pub
    :
    | KW_PUB
    ;

struct_decl
    : struct_kind KW_STRUCT UPPER_IDENT opt_generic_params '{' opt_field_list '}'
    ;

struct_kind
    :
    | KW_VALUE
    | KW_LINEAR
    | KW_ARENA
    | KW_EXTERN
    | LOWER_IDENT '(' LOWER_IDENT ')'
      {
          bool ok_w = ($1.len == 4u && memcmp($1.ptr, "wire", 4u) == 0);
          bool ok_e = ($3.len == 2u &&
                       (memcmp($3.ptr, "le", 2u) == 0 || memcmp($3.ptr, "be", 2u) == 0));
          if (!ok_w || !ok_e) { YYERROR; }
      }
    ;

opt_generic_params
    :
    | '[' generic_param_list ']'
    ;

generic_param_list
    : generic_param
    | generic_param_list ',' generic_param
    ;

generic_param
    : UPPER_IDENT
    | UPPER_IDENT ':' trait_bound_list
    | LOWER_IDENT
    ;

trait_bound_list
    : UPPER_IDENT
    | trait_bound_list '+' UPPER_IDENT
    ;

opt_field_list
    :
    | field_list opt_comma
    ;

field_list
    : field_decl
    | field_list ',' field_decl
    ;

field_decl
    : LOWER_IDENT ':' type_expr
    ;

opt_comma
    :
    | ','
    ;

enum_decl
    : KW_ENUM UPPER_IDENT opt_generic_params '{' variant_list opt_comma '}'
    ;

variant_list
    : variant_decl
    | variant_list ',' variant_decl
    ;

variant_decl
    : UPPER_IDENT
    | UPPER_IDENT '(' type_arg_list ')'
    ;

fn_decl
    : fn_sig block
    ;

fn_sig
    : KW_FN LOWER_IDENT opt_generic_params '(' opt_param_list ')' ARROW ret_type_expr opt_effects
    ;

opt_param_list
    :
    | param_list opt_comma
    ;

param_list
    : param_decl
    | param_list ',' param_decl
    ;

param_decl
    : LOWER_IDENT ':' type_expr
    | LOWER_IDENT ':' KW_READ type_expr
    | LOWER_IDENT ':' KW_READ '[' LOWER_IDENT ']' type_expr
    | LOWER_IDENT ':' KW_INOUT type_expr
    | LOWER_IDENT ':' KW_INOUT '[' LOWER_IDENT ']' type_expr
    | LOWER_IDENT ':' KW_TAKE type_expr
    ;

opt_effects
    :
    | KW_WITH effect_list
    ;

effect_list
    : UPPER_IDENT
    | effect_list ',' UPPER_IDENT
    ;

array_len_spec
    : INT_LIT
    | UPPER_IDENT
    | LOWER_IDENT
    ;

fn_type_effect_list
    : UPPER_IDENT
    | fn_type_effect_list '+' UPPER_IDENT
    ;

extern_c_abi
    : KW_EXTERN STR_LIT
      {
          if ($2.len != 3u || memcmp($2.ptr, "\"C\"", 3u) != 0) {
              yyerror("unsupported ABI string");
              YYERROR;
          }
      }
    ;

ret_type_expr
    : UPPER_IDENT
    | KW_SCALAR_UPPER
    | UPPER_IDENT '(' type_arg_list ')'
    | LOWER_IDENT
    | '[' type_expr ';' array_len_spec ']'
    | KW_FN '(' opt_fn_param_types ')' ARROW ret_type_expr
    | extern_c_abi KW_FN '(' opt_fn_param_types ')' ARROW ret_type_expr
    | '(' type_expr ')'
    ;

type_expr
    : ret_type_expr
    | KW_FN '(' opt_fn_param_types ')' ARROW ret_type_expr KW_WITH fn_type_effect_list
    ;

opt_fn_param_types
    :
    | fn_param_type_list opt_comma
    ;

fn_param_type_list
    : fn_param_type
    | fn_param_type_list ',' fn_param_type
    ;

fn_param_type
    : type_expr
    | KW_READ type_expr
    | KW_INOUT type_expr
    | KW_TAKE type_expr
    | LOWER_IDENT ':' opt_callback_mode type_expr
    ;

type_arg_list
    : type_expr
    | type_arg_list ',' type_expr
    ;

block
    : '{' stmt_list '}'
    ;

stmt_list
    :
    | stmt_list stmt
    ;

stmt
    : KW_LET LOWER_IDENT opt_type_annot '=' rhs_expr
    | KW_LET UPPER_IDENT opt_type_args '{' opt_field_bind_list '}' '=' expr
    | KW_VAR LOWER_IDENT opt_type_annot '=' rhs_expr
    | UNDERSCORE '=' rhs_expr
    | lvalue assign_op rhs_expr
    | KW_RETURN rhs_expr
    | KW_BREAK
    | KW_CONTINUE
    | KW_RETRY
    | KW_YIELD rhs_expr
    | if_stmt
    | KW_WHILE cond_expr block
    | for_stmt
    | KW_MATCH cond_expr '{' match_arm_list '}'
    | KW_MATCH KW_READ cond_expr '{' match_arm_list '}'
    | KW_WITH KW_COWN LOWER_IDENT '=' cond_expr block opt_cown_close
    | KW_WITH opt_var LOWER_IDENT '=' cond_expr block
      KW_CLOSE LOWER_IDENT '(' KW_TAKE LOWER_IDENT ')'
    | KW_WITH opt_var LOWER_IDENT '=' cond_expr block
      KW_CLOSE UPPER_IDENT '.' LOWER_IDENT '(' KW_TAKE LOWER_IDENT ')'
    | KW_DEFER LOWER_IDENT '(' KW_TAKE LOWER_IDENT ')'
    | KW_DEFER UPPER_IDENT '.' LOWER_IDENT '(' KW_TAKE LOWER_IDENT ')'
    | KW_ERRDEFER LOWER_IDENT '(' KW_TAKE LOWER_IDENT ')'
    | KW_ERRDEFER UPPER_IDENT '.' LOWER_IDENT '(' KW_TAKE LOWER_IDENT ')'
    | when_chain
    | KW_HANDLE UPPER_IDENT KW_WITH UPPER_IDENT block
    | KW_SCOPE '{' stmt stmt_list '}'
    | KW_SPAWN '[' opt_capture_list ']' block
    | LOWER_IDENT '(' opt_call_args ')'
    | KW_SCALAR_UPPER '(' opt_call_args ')'
    | KW_TRY LOWER_IDENT opt_try_else
    | KW_TRY LOWER_IDENT '(' opt_call_args ')' opt_try_else
    | UPPER_IDENT '.' LOWER_IDENT '(' opt_call_args ')'
    | KW_TRY UPPER_IDENT '.' LOWER_IDENT '(' opt_call_args ')' opt_try_else
    ;

opt_try_else
    :
    | KW_ELSE unary_expr
    ;

opt_type_annot
    :
    | ':' type_expr
    ;

opt_type_args
    :
    | '(' type_arg_list ')'
    ;

if_expr
    : KW_IF cond_expr block KW_ELSE block
    | KW_IF cond_expr block KW_ELSE if_expr
    ;

rhs_expr
    : expr
    | when_chain
    | KW_ISOLATE block
    | if_expr
    | KW_MATCH cond_expr '{' match_arm_list '}'
    | KW_MATCH KW_READ cond_expr '{' match_arm_list '}'
    ;

opt_cown_close
    :
    | KW_CLOSE LOWER_IDENT '(' KW_TAKE LOWER_IDENT ')'
    | KW_CLOSE UPPER_IDENT '.' LOWER_IDENT '(' KW_TAKE LOWER_IDENT ')'
    ;

when_chain
    : when_clause
    | when_chain KW_OR when_clause
    ;

when_clause
    : KW_WHEN '(' when_item_list ')' block
    ;

when_item_list
    : when_item
    | when_item_list ',' when_item
    ;

when_item
    : LOWER_IDENT
    | KW_READ LOWER_IDENT
    | KW_INOUT LOWER_IDENT
    ;

lvalue
    : LOWER_IDENT
    | lvalue '.' LOWER_IDENT
    | lvalue '[' expr ']'
    ;

assign_op
    : '='
    | PLUSEQ
    | MINUSEQ
    | PLUS_WRAP_EQ
    | MINUS_WRAP_EQ
    ;

match_arm_list
    : match_arm
    | match_arm_list match_arm
    ;

match_arm
    : match_pat FAT_ARROW block
    ;

match_pat
    : UPPER_IDENT '.' UPPER_IDENT
    | UPPER_IDENT '.' UPPER_IDENT '(' pat_bind_list ')'
    | KW_OK '(' pat_bind ')'
    | KW_ERR '(' pat_bind ')'
    | INT_LIT
    | '-' INT_LIT
    | CHAR_LIT
    | KW_TRUE
    | KW_FALSE
    | UNDERSCORE
    ;

pat_bind_list
    : pat_bind
    | pat_bind_list ',' pat_bind
    ;

pat_bind
    : LOWER_IDENT
    | UNDERSCORE
    ;

opt_var
    :
    | KW_VAR
    ;

opt_read
    :
    | KW_READ
    ;

for_stmt
    : KW_FOR LOWER_IDENT KW_IN cond_expr DOTDOT cond_expr block
    | KW_FOR LOWER_IDENT KW_IN KW_READ cond_expr block
    | KW_FOR LOWER_IDENT KW_IN cond_expr block
    | KW_FOR LOWER_IDENT ',' LOWER_IDENT KW_IN opt_read cond_expr block
    ;

if_stmt
    : KW_IF cond_expr block
    | KW_IF cond_expr block KW_ELSE block
    | KW_IF cond_expr block KW_ELSE if_stmt
    ;

opt_capture_list
    :
    | capture_list
    ;

capture_list
    : capture_item
    | capture_list ',' capture_item
    ;

capture_item
    : LOWER_IDENT
    | KW_VAR LOWER_IDENT
    | KW_TAKE LOWER_IDENT
    ;

expr
    : closure_expr
    | or_expr
    ;

or_expr
    : or_expr KW_OR or_expr
    | or_expr KW_AND or_expr
    | or_expr EQEQ or_expr
    | or_expr BANGEQ or_expr
    | or_expr '<' or_expr
    | or_expr '>' or_expr
    | or_expr LE or_expr
    | or_expr GE or_expr
    | or_expr '|' or_expr
    | or_expr '^' or_expr
    | or_expr '&' or_expr
    | or_expr SHL or_expr
    | or_expr SHR or_expr
    | or_expr '+' or_expr
    | or_expr '-' or_expr
    | or_expr PLUS_WRAP or_expr
    | or_expr MINUS_WRAP or_expr
    | or_expr '*' or_expr
    | or_expr STAR_WRAP or_expr
    | or_expr '/' or_expr
    | or_expr '%' or_expr
    | unary_expr
    ;

unary_expr
    : KW_TRY postfix_expr opt_try_else
    | KW_NOT unary_expr
    | '~' unary_expr
    | '-' unary_expr
    | postfix_expr
    ;

postfix_expr
    : non_upper_postfix
    | UPPER_IDENT
    | KW_SCALAR_UPPER
    ;

non_upper_postfix
    : primary_expr
    | UPPER_IDENT '{' opt_field_init_list '}'
    | UPPER_IDENT '(' type_arg_list ')' '{' opt_field_init_list '}'
    | UPPER_IDENT '.' UPPER_IDENT
    | UPPER_IDENT '.' UPPER_IDENT '(' opt_enum_args ')'
    | UPPER_IDENT '(' type_arg_list ')' '.' UPPER_IDENT
    | UPPER_IDENT '(' type_arg_list ')' '.' UPPER_IDENT '(' opt_enum_args ')'
    | UPPER_IDENT '.' LOWER_IDENT '(' opt_call_args ')'
    | UPPER_IDENT '.' LOWER_IDENT
    | UPPER_IDENT '[' expr ']'
    | UPPER_IDENT '[' expr DOTDOT expr ']'
    | non_upper_postfix '.' LOWER_IDENT
    | non_upper_postfix '[' expr ']'
    | non_upper_postfix '[' expr DOTDOT expr ']'
    ;

primary_expr
    : INT_LIT
    | FLOAT_LIT
    | CHAR_LIT
    | STR_LIT
    | KW_TRUE
    | KW_FALSE
    | LOWER_IDENT
    | LOWER_IDENT '(' opt_call_args ')'
    | KW_SCALAR_UPPER '(' opt_call_args ')'
    | KW_OK '(' expr ')'
    | KW_ERR '(' expr ')'
    | '[' expr ';' expr ']'
    | '[' array_elem_list opt_comma ']'
    | '(' ')'
    | '(' expr ')'
    ;

array_elem_list
    : expr
    | array_elem_list ',' expr
    ;

closure_expr
    : '|' '|' opt_closure_ret closure_body
    | '|' closure_param_list opt_comma '|' opt_closure_ret closure_body
    ;

closure_body
    : block
    | FAT_ARROW expr
    ;

opt_closure_ret
    :
    | ARROW ret_type_expr opt_effects
    ;

closure_param_list
    : closure_param
    | closure_param_list ',' closure_param
    ;

opt_callback_mode
    :
    | KW_READ
    | KW_INOUT
    | KW_TAKE
    ;

closure_param
    : LOWER_IDENT
    | UNDERSCORE
    | LOWER_IDENT ':' opt_callback_mode type_expr
    | UNDERSCORE ':' opt_callback_mode type_expr
    ;

cond_expr
    : cond_expr KW_OR cond_expr
    | cond_expr KW_AND cond_expr
    | cond_expr EQEQ cond_expr
    | cond_expr BANGEQ cond_expr
    | cond_expr '<' cond_expr
    | cond_expr '>' cond_expr
    | cond_expr LE cond_expr
    | cond_expr GE cond_expr
    | cond_expr '|' cond_expr
    | cond_expr '^' cond_expr
    | cond_expr '&' cond_expr
    | cond_expr SHL cond_expr
    | cond_expr SHR cond_expr
    | cond_expr '+' cond_expr
    | cond_expr '-' cond_expr
    | cond_expr PLUS_WRAP cond_expr
    | cond_expr MINUS_WRAP cond_expr
    | cond_expr '*' cond_expr
    | cond_expr STAR_WRAP cond_expr
    | cond_expr '/' cond_expr
    | cond_expr '%' cond_expr
    | cond_unary
    ;

opt_cond_try_else
    :
    | KW_ELSE cond_unary
    ;

cond_unary
    : KW_TRY cond_postfix opt_cond_try_else
    | KW_NOT cond_unary
    | '~' cond_unary
    | '-' cond_unary
    | cond_postfix
    ;

cond_postfix
    : cond_non_upper_postfix
    | UPPER_IDENT
    ;

cond_non_upper_postfix
    : cond_primary
    | UPPER_IDENT '.' UPPER_IDENT
    | UPPER_IDENT '.' UPPER_IDENT '(' opt_enum_args ')'
    | UPPER_IDENT '(' type_arg_list ')' '.' UPPER_IDENT
    | UPPER_IDENT '(' type_arg_list ')' '.' UPPER_IDENT '(' opt_enum_args ')'
    | UPPER_IDENT '.' LOWER_IDENT '(' opt_call_args ')'
    | UPPER_IDENT '.' LOWER_IDENT
    | UPPER_IDENT '[' expr ']'
    | UPPER_IDENT '[' expr DOTDOT expr ']'
    | cond_non_upper_postfix '.' LOWER_IDENT
    | cond_non_upper_postfix '[' expr ']'
    | cond_non_upper_postfix '[' expr DOTDOT expr ']'
    ;

cond_primary
    : INT_LIT
    | FLOAT_LIT
    | CHAR_LIT
    | STR_LIT
    | KW_TRUE
    | KW_FALSE
    | LOWER_IDENT
    | LOWER_IDENT '(' opt_call_args ')'
    | KW_SCALAR_UPPER '(' opt_call_args ')'
    | KW_OK '(' expr ')'
    | KW_ERR '(' expr ')'
    | '[' expr ';' expr ']'
    | '[' array_elem_list opt_comma ']'
    | '(' ')'
    | '(' expr ')'
    ;

opt_call_args
    :
    | call_arg_list opt_comma
    ;

opt_enum_args
    :
    | enum_arg_list opt_comma
    ;

enum_arg_list
    : expr
    | enum_arg_list ',' expr
    ;

call_arg_list
    : call_arg
    | call_arg_list ',' call_arg
    ;

compound_type_arg
    : UPPER_IDENT '(' type_arg_list ')'
    | '[' compound_type_arg ';' array_len_spec ']'
    | KW_FN '(' opt_fn_param_types ')' ARROW ret_type_expr
    | KW_FN '(' opt_fn_param_types ')' ARROW ret_type_expr KW_WITH fn_type_effect_list
    | extern_c_abi KW_FN '(' opt_fn_param_types ')' ARROW ret_type_expr
    ;

call_arg
    : expr
    | KW_READ expr
    | KW_INOUT expr
    | KW_TAKE expr
    | compound_type_arg
    ;

opt_field_init_list
    :
    | field_init_list opt_comma
    ;

field_init_list
    : field_init
    | field_init_list ',' field_init
    ;

field_init
    : LOWER_IDENT ':' expr
    ;

opt_field_bind_list
    :
    | field_bind_list opt_comma
    ;

field_bind_list
    : field_bind
    | field_bind_list ',' field_bind
    ;

field_bind
    : LOWER_IDENT ':' LOWER_IDENT
    | LOWER_IDENT ':' UNDERSCORE
    ;

%%

void yyerror(const char *s) {
    fprintf(stderr, "parse error: %s\n", s);
}
