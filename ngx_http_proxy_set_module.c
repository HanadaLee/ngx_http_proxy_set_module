
/*
 * Copyright (C) Hanada
 */


#include <ngx_config.h>
#include <ngx_core.h>
#include <ngx_http.h>
#include <ngx_http_proxy_filter_module.h>

#if (NGX_EXPR)
#include <ngx_http_expr_module.h>
#endif


typedef struct {
    ngx_int_t                  index;
    ngx_uint_t                 slot;
    ngx_http_complex_value_t   value;
    ngx_http_set_variable_pt   set_handler;
#if (NGX_EXPR)
    ngx_expr_when_id_t         expr_id;
#else
    ngx_http_complex_value_t  *filter;
    ngx_int_t                  negative;
#endif
} ngx_http_proxy_set_variable_t;


typedef struct {
    ngx_array_t               *vars;
    ngx_uint_t                 slots;
} ngx_http_proxy_set_loc_conf_t;


static char *ngx_http_proxy_set(ngx_conf_t *cf, ngx_command_t *cmd,
    void *conf);
static ngx_int_t ngx_http_proxy_set_filter(ngx_http_request_t *r,
    ngx_http_proxy_filter_ctx_t *ctx);
static ngx_int_t ngx_http_proxy_set_variable(ngx_http_request_t *r,
    ngx_http_variable_value_t *v, uintptr_t data);
static void *ngx_http_proxy_set_create_loc_conf(ngx_conf_t *cf);
static char *ngx_http_proxy_set_merge_loc_conf(ngx_conf_t *cf,
    void *parent, void *child);
static ngx_int_t ngx_http_proxy_set_init(ngx_conf_t *cf);


static ngx_command_t  ngx_http_proxy_set_commands[] = {

    { ngx_string("proxy_set"),
      NGX_HTTP_MAIN_CONF|NGX_HTTP_SRV_CONF|NGX_HTTP_LOC_CONF
#if (NGX_EXPR)
                        |NGX_HTTP_MAIN_WHEN_CONF|NGX_HTTP_SRV_WHEN_CONF
                        |NGX_HTTP_LOC_WHEN_CONF|NGX_CONF_TAKE2,
#else
                        |NGX_CONF_TAKE23,
#endif
      ngx_http_proxy_set,
      NGX_HTTP_LOC_CONF_OFFSET,
      0,
      NULL },

      ngx_null_command
};


static ngx_http_module_t  ngx_http_proxy_set_module_ctx = {
    NULL,                                 /* preconfiguration */
    ngx_http_proxy_set_init,              /* postconfiguration */

    NULL,                                 /* create main conf */
    NULL,                                 /* init main conf */

    NULL,                                 /* create srv conf */
    NULL,                                 /* merge srv conf */

    ngx_http_proxy_set_create_loc_conf,   /* create loc conf */
    ngx_http_proxy_set_merge_loc_conf     /* merge loc conf */
};


ngx_module_t  ngx_http_proxy_set_module = {
    NGX_MODULE_V1,
    &ngx_http_proxy_set_module_ctx,       /* module context */
    ngx_http_proxy_set_commands,          /* module directives */
    NGX_HTTP_MODULE,                      /* module type */
    NULL,                                 /* init master */
    NULL,                                 /* init module */
    NULL,                                 /* init process */
    NULL,                                 /* init thread */
    NULL,                                 /* exit thread */
    NULL,                                 /* exit process */
    NULL,                                 /* exit master */
    NGX_MODULE_V1_PADDING
};


static ngx_int_t
ngx_http_proxy_set_filter(ngx_http_request_t *r,
    ngx_http_proxy_filter_ctx_t *ctx)
{
    ngx_str_t                             val;
    ngx_http_variable_t                  *v;
    ngx_http_variable_value_t            *vv;
    ngx_http_proxy_set_loc_conf_t        *plcf;
    ngx_http_proxy_set_variable_t        *pv, *last;
    ngx_http_core_main_conf_t            *cmcf;
    u_char                               *selected, local[32];

    ngx_log_debug0(NGX_LOG_DEBUG_HTTP, r->connection->log, 0,
                   "proxy set filter");

    plcf = ngx_http_get_module_loc_conf(r, ngx_http_proxy_set_module);

    if (ctx->headers_in == NULL) {
        return NGX_DECLINED;
    }

    if (plcf->vars == NULL) {
        return NGX_DECLINED;
    }

    cmcf = ngx_http_get_module_main_conf(r, ngx_http_core_module);
    v = cmcf->variables.elts;

    pv = plcf->vars->elts;
    last = pv + plcf->vars->nelts;

    selected = local;
    if (plcf->slots <= sizeof(local)) {
        ngx_memzero(local, plcf->slots);

    } else {
        selected = ngx_pcalloc(r->pool, plcf->slots);
        if (selected == NULL) {
            return NGX_ERROR;
        }
    }

    while (pv < last) {
        if (pv->slot != NGX_CONF_UNSET_UINT && selected[pv->slot]) {
            pv++;
            continue;
        }

#if (NGX_EXPR)
        if (ngx_http_expr_get_result(r, pv->expr_id) != NGX_EXPR_WHEN_HIT)
        {
            pv++;
            continue;
        }
#else
        if (pv->filter) {
            if (ngx_http_complex_value(r, pv->filter, &val) != NGX_OK) {
                return NGX_ERROR;
            }

            if (val.len == 0 || (val.len == 1 && val.data[0] == '0')) {
                if (!pv->negative) {
                    pv++;
                    continue;
                }

            } else {
                if (pv->negative) {
                    pv++;
                    continue;
                }
            }
        }
#endif

        /*
         * explicitly set new value to make sure it will be available after
         * internal redirects
         */

        vv = &r->variables[pv->index];

        if (ngx_http_complex_value(r, &pv->value, &val) != NGX_OK) {
            return NGX_ERROR;
        }

        if (pv->slot != NGX_CONF_UNSET_UINT) {
            selected[pv->slot] = 1;
        }

        vv->valid = 1;
        vv->not_found = 0;
        vv->data = val.data;
        vv->len = val.len;

        if (pv->set_handler) {
            /*
             * set_handler only available in cmcf->variables_keys, so we store
             * it explicitly
             */

            pv->set_handler(r, vv, v[pv->index].data);
        }

        pv++;
    }

    return NGX_DECLINED;
}


static void
ngx_http_proxy_set_index(ngx_http_proxy_set_loc_conf_t *conf,
    ngx_http_proxy_set_variable_t *var)
{
    ngx_http_proxy_set_variable_t  *v;

    var->slot = NGX_CONF_UNSET_UINT;

    for (v = conf->vars->elts; v < var; v++) {
        if (v->index != var->index) {
            continue;
        }

        if (v->slot == NGX_CONF_UNSET_UINT) {
            v->slot = conf->slots++;
        }

        var->slot = v->slot;
        return;
    }
}


static char *
ngx_http_proxy_set(ngx_conf_t *cf, ngx_command_t *cmd, void *conf)
{
    ngx_http_proxy_set_loc_conf_t *plcf = conf;

    ngx_str_t                           *value;
    ngx_http_variable_t                 *v;
    ngx_http_proxy_set_variable_t       *pv;
#if !(NGX_EXPR)
    ngx_str_t                            s;
#endif
    ngx_http_compile_complex_value_t     ccv;

    value = cf->args->elts;

    if (value[1].data[0] != '$') {
        ngx_conf_log_error(NGX_LOG_EMERG, cf, 0,
                           "invalid variable name \"%V\"", &value[1]);
        return NGX_CONF_ERROR;
    }

    value[1].len--;
    value[1].data++;

    if (plcf->vars == NGX_CONF_UNSET_PTR) {
        plcf->vars = ngx_array_create(
            cf->pool, 1, sizeof(ngx_http_proxy_set_variable_t));
        if (plcf->vars == NULL) {
            return NGX_CONF_ERROR;
        }
    }

    pv = ngx_array_push(plcf->vars);
    if (pv == NULL) {
        return NGX_CONF_ERROR;
    }

#if (NGX_EXPR)
    pv->expr_id = ngx_expr_get_associated_when_id(cf);
#endif

    v = ngx_http_add_variable(cf, &value[1], NGX_HTTP_VAR_CHANGEABLE);
    if (v == NULL) {
        return NGX_CONF_ERROR;
    }

    pv->index = ngx_http_get_variable_index(cf, &value[1]);
    if (pv->index == NGX_ERROR) {
        return NGX_CONF_ERROR;
    }

    if (v->get_handler == NULL) {
        v->get_handler = ngx_http_proxy_set_variable;
        v->data = (uintptr_t) pv;
    }

    pv->set_handler = v->set_handler;
    ngx_http_proxy_set_index(plcf, pv);

    ngx_memzero(&ccv, sizeof(ngx_http_compile_complex_value_t));

    ccv.cf = cf;
    ccv.value = &value[2];
    ccv.complex_value = &pv->value;

    if (ngx_http_compile_complex_value(&ccv) != NGX_OK) {
        return NGX_CONF_ERROR;
    }

#if !(NGX_EXPR)
    if (cf->args->nelts == 4) {

        if (ngx_strncmp(value[3].data, "if=", 3) == 0) {
            s.len = value[3].len - 3;
            s.data = value[3].data + 3;
            pv->negative = 0;

        } else if (ngx_strncmp(value[3].data, "if!=", 4) == 0) {
            s.len = value[3].len - 4;
            s.data = value[3].data + 4;
            pv->negative = 1;

        } else {
            ngx_conf_log_error(NGX_LOG_EMERG, cf, 0,
                               "invalid parameter \"%V\"", &value[3]);
            return NGX_CONF_ERROR;
        }

        ngx_memzero(&ccv, sizeof(ngx_http_compile_complex_value_t));

        ccv.cf = cf;
        ccv.value = &s;
        ccv.complex_value = ngx_palloc(cf->pool,
                                       sizeof(ngx_http_complex_value_t));
        if (ccv.complex_value == NULL) {
            return NGX_CONF_ERROR;
        }

        if (ngx_http_compile_complex_value(&ccv) != NGX_OK) {
            return NGX_CONF_ERROR;
        }

        pv->filter = ccv.complex_value;

    } else {
        pv->negative = 0;
        pv->filter = NULL;
    }
#endif

    return NGX_CONF_OK;
}


static ngx_int_t
ngx_http_proxy_set_variable(ngx_http_request_t *r,
    ngx_http_variable_value_t *v, uintptr_t data)
{
    ngx_log_debug0(NGX_LOG_DEBUG_HTTP, r->connection->log, 0,
                   "proxy set variable");

    v->not_found = 1;

    return NGX_OK;
}


static void *
ngx_http_proxy_set_create_loc_conf(ngx_conf_t *cf)
{
    ngx_http_proxy_set_loc_conf_t *conf;

    conf = ngx_pcalloc(cf->pool, sizeof(ngx_http_proxy_set_loc_conf_t));
    if (conf == NULL) {
        return NULL;
    }

    conf->vars = NGX_CONF_UNSET_PTR;

    return conf;
}


static char *
ngx_http_proxy_set_merge_loc_conf(ngx_conf_t *cf,
    void *parent, void *child)
{
    ngx_http_proxy_set_loc_conf_t  *prev = parent;
    ngx_http_proxy_set_loc_conf_t  *conf = child;

    ngx_http_proxy_set_variable_t      *pvars, *cvars, *nvar;
    ngx_uint_t                          i, j, found;
    ngx_uint_t                          cvars_nelts;

    if (conf->vars == NGX_CONF_UNSET_PTR) {
        conf->vars = (prev->vars == NGX_CONF_UNSET_PTR) ? NULL : prev->vars;
        conf->slots = prev->slots;

    } else if (prev->vars != NGX_CONF_UNSET_PTR && prev->vars != NULL) {

        pvars = prev->vars->elts;
        cvars_nelts = conf->vars->nelts;
        for (i = 0; i < prev->vars->nelts; i++) {
            cvars = conf->vars->elts;
            found = 0;

            for (j = 0; j < cvars_nelts; j++) {
                if (cvars[j].index != pvars[i].index) {
                    continue;
                }

#if (NGX_EXPR)
                if (cvars[j].expr_id != NGX_EXPR_NO_WHEN_ID) {
                    continue;
                }
#else
                if (cvars[j].filter != NULL) {
                    continue;
                }
#endif

                found = 1;
                break;
            }

            if (!found) {
                nvar = ngx_array_push(conf->vars);
                if (nvar == NULL) {
                    return NGX_CONF_ERROR;
                }

                *nvar = pvars[i];
                ngx_http_proxy_set_index(conf, nvar);
            }
        }
    }

    return NGX_CONF_OK;
}


static ngx_int_t
ngx_http_proxy_set_init(ngx_conf_t *cf)
{
    ngx_http_proxy_filter_pt           *h;
    ngx_http_proxy_filter_main_conf_t  *pmcf;

    pmcf = ngx_http_conf_get_module_main_conf(cf,
                                              ngx_http_proxy_filter_module);
    if (pmcf == NULL) {
        return NGX_ERROR;
    }

    h = ngx_array_push(&pmcf->phases[NGX_HTTP_PROXY_HEADER_FILTER]);
    if (h == NULL) {
        return NGX_ERROR;
    }

    *h = ngx_http_proxy_set_filter;

    return NGX_OK;
}
