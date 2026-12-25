-- The schema of a server of GraphQL read from its introspection, for the
-- REST client: the rows of the tree, the SDL of a type, a field put into a
-- query.  Run as the entry of a package with the lib/ of rest.

local gs = require("gqlschema")
local jsonparse = require("jsonparse")
local checks = require("checks")

-- The introspection graphql-js 17 gives of this schema:
--   schema { query: Root mutation: Change }
--   "The roots of reading"
--   type Root { orders(first: Int, status: OrderStatus = PAID): [Order!]!
--               order(id: ID!): Order node(id: ID!): Node }
--   type Change { cancel(id: ID!): Order }
--   interface Node { id: ID! }
--   "An order"
--   type Order implements Node { id: ID! "The buyer of the order" customer: Customer!
--                                legacyId: Int @deprecated(reason: "use id") status: OrderStatus }
--   type Customer implements Node { id: ID! name: String }
--   union Thing = Order | Customer
--   enum OrderStatus { PAID NEW @deprecated }
--   input OrderFilter { limit: Int = 10 status: OrderStatus }
--   scalar Date @specifiedBy(url: "https://tools.ietf.org/html/rfc3339")
-- its lines cut at 100 characters, put together again below
local INTROSPECTION = [==[
{"data":{"__schema":{"description":null,"queryType":{"name":"Root","kind":"OBJECT"},"mutationType":{
"name":"Change","kind":"OBJECT"},"subscriptionType":null,"types":[{"kind":"OBJECT","name":"Root","de
scription":"The roots of reading","specifiedByURL":null,"isOneOf":null,"fields":[{"name":"orders","d
escription":null,"args":[{"name":"first","description":null,"type":{"kind":"SCALAR","name":"Int","of
Type":null},"defaultValue":null,"isDeprecated":false,"deprecationReason":null},{"name":"status","des
cription":null,"type":{"kind":"ENUM","name":"OrderStatus","ofType":null},"defaultValue":"PAID","isDe
precated":false,"deprecationReason":null}],"type":{"kind":"NON_NULL","name":null,"ofType":{"name":nu
ll,"kind":"LIST","ofType":{"name":null,"kind":"NON_NULL","ofType":{"name":"Order","kind":"OBJECT","o
fType":null}}}},"isDeprecated":false,"deprecationReason":null},{"name":"order","description":null,"a
rgs":[{"name":"id","description":null,"type":{"kind":"NON_NULL","name":null,"ofType":{"name":"ID","k
ind":"SCALAR","ofType":null}},"defaultValue":null,"isDeprecated":false,"deprecationReason":null}],"t
ype":{"kind":"OBJECT","name":"Order","ofType":null},"isDeprecated":false,"deprecationReason":null},{
"name":"node","description":null,"args":[{"name":"id","description":null,"type":{"kind":"NON_NULL","
name":null,"ofType":{"name":"ID","kind":"SCALAR","ofType":null}},"defaultValue":null,"isDeprecated":
false,"deprecationReason":null}],"type":{"kind":"INTERFACE","name":"Node","ofType":null},"isDeprecat
ed":false,"deprecationReason":null}],"inputFields":null,"interfaces":[],"enumValues":null,"possibleT
ypes":null},{"kind":"SCALAR","name":"Int","description":"The `Int` scalar type represents non-fracti
onal signed whole numeric values. Int can represent values between -(2^31) and 2^31 - 1.","specified
ByURL":null,"isOneOf":null,"fields":null,"inputFields":null,"interfaces":null,"enumValues":null,"pos
sibleTypes":null},{"kind":"SCALAR","name":"ID","description":"The `ID` scalar type represents a uniq
ue identifier, often used to refetch an object or as key for a cache. The ID type appears in a JSON 
response as a String; however, it is not intended to be human-readable. When expected as an input ty
pe, any string (such as `\"4\"`) or integer (such as `4`) input value will be accepted as an ID.","s
pecifiedByURL":null,"isOneOf":null,"fields":null,"inputFields":null,"interfaces":null,"enumValues":n
ull,"possibleTypes":null},{"kind":"OBJECT","name":"Change","description":null,"specifiedByURL":null,
"isOneOf":null,"fields":[{"name":"cancel","description":null,"args":[{"name":"id","description":null
,"type":{"kind":"NON_NULL","name":null,"ofType":{"name":"ID","kind":"SCALAR","ofType":null}},"defaul
tValue":null,"isDeprecated":false,"deprecationReason":null}],"type":{"kind":"OBJECT","name":"Order",
"ofType":null},"isDeprecated":false,"deprecationReason":null}],"inputFields":null,"interfaces":[],"e
numValues":null,"possibleTypes":null},{"kind":"INTERFACE","name":"Node","description":null,"specifie
dByURL":null,"isOneOf":null,"fields":[{"name":"id","description":null,"args":[],"type":{"kind":"NON_
NULL","name":null,"ofType":{"name":"ID","kind":"SCALAR","ofType":null}},"isDeprecated":false,"deprec
ationReason":null}],"inputFields":null,"interfaces":[],"enumValues":null,"possibleTypes":[{"kind":"O
BJECT","name":"Order","ofType":null},{"kind":"OBJECT","name":"Customer","ofType":null}]},{"kind":"OB
JECT","name":"Order","description":"An order","specifiedByURL":null,"isOneOf":null,"fields":[{"name"
:"id","description":null,"args":[],"type":{"kind":"NON_NULL","name":null,"ofType":{"name":"ID","kind
":"SCALAR","ofType":null}},"isDeprecated":false,"deprecationReason":null},{"name":"customer","descri
ption":"The buyer of the order","args":[],"type":{"kind":"NON_NULL","name":null,"ofType":{"name":"Cu
stomer","kind":"OBJECT","ofType":null}},"isDeprecated":false,"deprecationReason":null},{"name":"lega
cyId","description":null,"args":[],"type":{"kind":"SCALAR","name":"Int","ofType":null},"isDeprecated
":true,"deprecationReason":"use id"},{"name":"status","description":null,"args":[],"type":{"kind":"E
NUM","name":"OrderStatus","ofType":null},"isDeprecated":false,"deprecationReason":null}],"inputField
s":null,"interfaces":[{"kind":"INTERFACE","name":"Node","ofType":null}],"enumValues":null,"possibleT
ypes":null},{"kind":"OBJECT","name":"Customer","description":null,"specifiedByURL":null,"isOneOf":nu
ll,"fields":[{"name":"id","description":null,"args":[],"type":{"kind":"NON_NULL","name":null,"ofType
":{"name":"ID","kind":"SCALAR","ofType":null}},"isDeprecated":false,"deprecationReason":null},{"name
":"name","description":null,"args":[],"type":{"kind":"SCALAR","name":"String","ofType":null},"isDepr
ecated":false,"deprecationReason":null}],"inputFields":null,"interfaces":[{"kind":"INTERFACE","name"
:"Node","ofType":null}],"enumValues":null,"possibleTypes":null},{"kind":"SCALAR","name":"String","de
scription":"The `String` scalar type represents textual data, represented as UTF-8 character sequenc
es. The String type is most often used by GraphQL to represent free-form human-readable text.","spec
ifiedByURL":null,"isOneOf":null,"fields":null,"inputFields":null,"interfaces":null,"enumValues":null
,"possibleTypes":null},{"kind":"UNION","name":"Thing","description":null,"specifiedByURL":null,"isOn
eOf":null,"fields":null,"inputFields":null,"interfaces":null,"enumValues":null,"possibleTypes":[{"ki
nd":"OBJECT","name":"Order","ofType":null},{"kind":"OBJECT","name":"Customer","ofType":null}]},{"kin
d":"ENUM","name":"OrderStatus","description":null,"specifiedByURL":null,"isOneOf":null,"fields":null
,"inputFields":null,"interfaces":null,"enumValues":[{"name":"PAID","description":null,"isDeprecated"
:false,"deprecationReason":null},{"name":"NEW","description":null,"isDeprecated":true,"deprecationRe
ason":"No longer supported"}],"possibleTypes":null},{"kind":"INPUT_OBJECT","name":"OrderFilter","des
cription":null,"specifiedByURL":null,"isOneOf":false,"fields":null,"inputFields":[{"name":"limit","d
escription":null,"type":{"kind":"SCALAR","name":"Int","ofType":null},"defaultValue":"10","isDeprecat
ed":false,"deprecationReason":null},{"name":"status","description":null,"type":{"kind":"ENUM","name"
:"OrderStatus","ofType":null},"defaultValue":null,"isDeprecated":false,"deprecationReason":null}],"i
nterfaces":null,"enumValues":null,"possibleTypes":null},{"kind":"SCALAR","name":"Date","description"
:null,"specifiedByURL":"https://tools.ietf.org/html/rfc3339","isOneOf":null,"fields":null,"inputFiel
ds":null,"interfaces":null,"enumValues":null,"possibleTypes":null},{"kind":"SCALAR","name":"Boolean"
,"description":"The `Boolean` scalar type represents `true` or `false`.","specifiedByURL":null,"isOn
eOf":null,"fields":null,"inputFields":null,"interfaces":null,"enumValues":null,"possibleTypes":null}
,{"kind":"OBJECT","name":"__Schema","description":"A GraphQL Schema defines the capabilities of a Gr
aphQL server. It exposes all available types and directives on the server, as well as the entry poin
ts for query, mutation, and subscription operations.","specifiedByURL":null,"isOneOf":null,"fields":
[{"name":"description","description":null,"args":[],"type":{"kind":"SCALAR","name":"String","ofType"
:null},"isDeprecated":false,"deprecationReason":null},{"name":"types","description":"A list of all t
ypes supported by this server.","args":[],"type":{"kind":"NON_NULL","name":null,"ofType":{"name":nul
l,"kind":"LIST","ofType":{"name":null,"kind":"NON_NULL","ofType":{"name":"__Type","kind":"OBJECT","o
fType":null}}}},"isDeprecated":false,"deprecationReason":null},{"name":"queryType","description":"Th
e type that query operations will be rooted at.","args":[],"type":{"kind":"NON_NULL","name":null,"of
Type":{"name":"__Type","kind":"OBJECT","ofType":null}},"isDeprecated":false,"deprecationReason":null
},{"name":"mutationType","description":"If this server supports mutation, the type that mutation ope
rations will be rooted at.","args":[],"type":{"kind":"OBJECT","name":"__Type","ofType":null},"isDepr
ecated":false,"deprecationReason":null},{"name":"subscriptionType","description":"If this server sup
port subscription, the type that subscription operations will be rooted at.","args":[],"type":{"kind
":"OBJECT","name":"__Type","ofType":null},"isDeprecated":false,"deprecationReason":null},{"name":"di
rectives","description":"A list of all directives supported by this server.","args":[{"name":"includ
eDeprecated","description":null,"type":{"kind":"NON_NULL","name":null,"ofType":{"name":"Boolean","ki
nd":"SCALAR","ofType":null}},"defaultValue":"false","isDeprecated":false,"deprecationReason":null}],
"type":{"kind":"NON_NULL","name":null,"ofType":{"name":null,"kind":"LIST","ofType":{"name":null,"kin
d":"NON_NULL","ofType":{"name":"__Directive","kind":"OBJECT","ofType":null}}}},"isDeprecated":false,
"deprecationReason":null}],"inputFields":null,"interfaces":[],"enumValues":null,"possibleTypes":null
},{"kind":"OBJECT","name":"__Type","description":"The fundamental unit of any GraphQL Schema is the 
type. There are many kinds of types in GraphQL as represented by the `__TypeKind` enum.\n\nDepending
 on the kind of a type, certain fields describe information about that type. Scalar types provide no
 information beyond a name, description and optional `specifiedByURL`, while Enum types provide thei
r values. Object and Interface types provide the fields they describe. Abstract types, Union and Int
erface, provide the Object types possible at runtime. List and NonNull types compose other types.","
specifiedByURL":null,"isOneOf":null,"fields":[{"name":"kind","description":null,"args":[],"type":{"k
ind":"NON_NULL","name":null,"ofType":{"name":"__TypeKind","kind":"ENUM","ofType":null}},"isDeprecate
d":false,"deprecationReason":null},{"name":"name","description":null,"args":[],"type":{"kind":"SCALA
R","name":"String","ofType":null},"isDeprecated":false,"deprecationReason":null},{"name":"descriptio
n","description":null,"args":[],"type":{"kind":"SCALAR","name":"String","ofType":null},"isDeprecated
":false,"deprecationReason":null},{"name":"specifiedByURL","description":null,"args":[],"type":{"kin
d":"SCALAR","name":"String","ofType":null},"isDeprecated":false,"deprecationReason":null},{"name":"f
ields","description":null,"args":[{"name":"includeDeprecated","description":null,"type":{"kind":"NON
_NULL","name":null,"ofType":{"name":"Boolean","kind":"SCALAR","ofType":null}},"defaultValue":"false"
,"isDeprecated":false,"deprecationReason":null}],"type":{"kind":"LIST","name":null,"ofType":{"name":
null,"kind":"NON_NULL","ofType":{"name":"__Field","kind":"OBJECT","ofType":null}}},"isDeprecated":fa
lse,"deprecationReason":null},{"name":"interfaces","description":null,"args":[],"type":{"kind":"LIST
","name":null,"ofType":{"name":null,"kind":"NON_NULL","ofType":{"name":"__Type","kind":"OBJECT","ofT
ype":null}}},"isDeprecated":false,"deprecationReason":null},{"name":"possibleTypes","description":nu
ll,"args":[],"type":{"kind":"LIST","name":null,"ofType":{"name":null,"kind":"NON_NULL","ofType":{"na
me":"__Type","kind":"OBJECT","ofType":null}}},"isDeprecated":false,"deprecationReason":null},{"name"
:"enumValues","description":null,"args":[{"name":"includeDeprecated","description":null,"type":{"kin
d":"NON_NULL","name":null,"ofType":{"name":"Boolean","kind":"SCALAR","ofType":null}},"defaultValue":
"false","isDeprecated":false,"deprecationReason":null}],"type":{"kind":"LIST","name":null,"ofType":{
"name":null,"kind":"NON_NULL","ofType":{"name":"__EnumValue","kind":"OBJECT","ofType":null}}},"isDep
recated":false,"deprecationReason":null},{"name":"inputFields","description":null,"args":[{"name":"i
ncludeDeprecated","description":null,"type":{"kind":"NON_NULL","name":null,"ofType":{"name":"Boolean
","kind":"SCALAR","ofType":null}},"defaultValue":"false","isDeprecated":false,"deprecationReason":nu
ll}],"type":{"kind":"LIST","name":null,"ofType":{"name":null,"kind":"NON_NULL","ofType":{"name":"__I
nputValue","kind":"OBJECT","ofType":null}}},"isDeprecated":false,"deprecationReason":null},{"name":"
ofType","description":null,"args":[],"type":{"kind":"OBJECT","name":"__Type","ofType":null},"isDepre
cated":false,"deprecationReason":null},{"name":"isOneOf","description":null,"args":[],"type":{"kind"
:"SCALAR","name":"Boolean","ofType":null},"isDeprecated":false,"deprecationReason":null}],"inputFiel
ds":null,"interfaces":[],"enumValues":null,"possibleTypes":null},{"kind":"ENUM","name":"__TypeKind",
"description":"An enum describing what kind of type a given `__Type` is.","specifiedByURL":null,"isO
neOf":null,"fields":null,"inputFields":null,"interfaces":null,"enumValues":[{"name":"SCALAR","descri
ption":"Indicates this type is a scalar.","isDeprecated":false,"deprecationReason":null},{"name":"OB
JECT","description":"Indicates this type is an object. `fields` and `interfaces` are valid fields.",
"isDeprecated":false,"deprecationReason":null},{"name":"INTERFACE","description":"Indicates this typ
e is an interface. `fields`, `interfaces`, and `possibleTypes` are valid fields.","isDeprecated":fal
se,"deprecationReason":null},{"name":"UNION","description":"Indicates this type is a union. `possibl
eTypes` is a valid field.","isDeprecated":false,"deprecationReason":null},{"name":"ENUM","descriptio
n":"Indicates this type is an enum. `enumValues` is a valid field.","isDeprecated":false,"deprecatio
nReason":null},{"name":"INPUT_OBJECT","description":"Indicates this type is an input object. `inputF
ields` is a valid field.","isDeprecated":false,"deprecationReason":null},{"name":"LIST","description
":"Indicates this type is a list. `ofType` is a valid field.","isDeprecated":false,"deprecationReaso
n":null},{"name":"NON_NULL","description":"Indicates this type is a non-null. `ofType` is a valid fi
eld.","isDeprecated":false,"deprecationReason":null}],"possibleTypes":null},{"kind":"OBJECT","name":
"__Field","description":"Object and Interface types are described by a list of Fields, each of which
 has a name, potentially a list of arguments, and a return type.","specifiedByURL":null,"isOneOf":nu
ll,"fields":[{"name":"name","description":null,"args":[],"type":{"kind":"NON_NULL","name":null,"ofTy
pe":{"name":"String","kind":"SCALAR","ofType":null}},"isDeprecated":false,"deprecationReason":null},
{"name":"description","description":null,"args":[],"type":{"kind":"SCALAR","name":"String","ofType":
null},"isDeprecated":false,"deprecationReason":null},{"name":"args","description":null,"args":[{"nam
e":"includeDeprecated","description":null,"type":{"kind":"NON_NULL","name":null,"ofType":{"name":"Bo
olean","kind":"SCALAR","ofType":null}},"defaultValue":"false","isDeprecated":false,"deprecationReaso
n":null}],"type":{"kind":"NON_NULL","name":null,"ofType":{"name":null,"kind":"LIST","ofType":{"name"
:null,"kind":"NON_NULL","ofType":{"name":"__InputValue","kind":"OBJECT","ofType":null}}}},"isDepreca
ted":false,"deprecationReason":null},{"name":"type","description":null,"args":[],"type":{"kind":"NON
_NULL","name":null,"ofType":{"name":"__Type","kind":"OBJECT","ofType":null}},"isDeprecated":false,"d
eprecationReason":null},{"name":"isDeprecated","description":null,"args":[],"type":{"kind":"NON_NULL
","name":null,"ofType":{"name":"Boolean","kind":"SCALAR","ofType":null}},"isDeprecated":false,"depre
cationReason":null},{"name":"deprecationReason","description":null,"args":[],"type":{"kind":"SCALAR"
,"name":"String","ofType":null},"isDeprecated":false,"deprecationReason":null}],"inputFields":null,"
interfaces":[],"enumValues":null,"possibleTypes":null},{"kind":"OBJECT","name":"__InputValue","descr
iption":"Arguments provided to Fields or Directives and the input fields of an InputObject are repre
sented as Input Values which describe their type and optionally a default value.","specifiedByURL":n
ull,"isOneOf":null,"fields":[{"name":"name","description":null,"args":[],"type":{"kind":"NON_NULL","
name":null,"ofType":{"name":"String","kind":"SCALAR","ofType":null}},"isDeprecated":false,"deprecati
onReason":null},{"name":"description","description":null,"args":[],"type":{"kind":"SCALAR","name":"S
tring","ofType":null},"isDeprecated":false,"deprecationReason":null},{"name":"type","description":nu
ll,"args":[],"type":{"kind":"NON_NULL","name":null,"ofType":{"name":"__Type","kind":"OBJECT","ofType
":null}},"isDeprecated":false,"deprecationReason":null},{"name":"defaultValue","description":"A Grap
hQL-formatted string representing the default value for this input value.","args":[],"type":{"kind":
"SCALAR","name":"String","ofType":null},"isDeprecated":false,"deprecationReason":null},{"name":"isDe
precated","description":null,"args":[],"type":{"kind":"NON_NULL","name":null,"ofType":{"name":"Boole
an","kind":"SCALAR","ofType":null}},"isDeprecated":false,"deprecationReason":null},{"name":"deprecat
ionReason","description":null,"args":[],"type":{"kind":"SCALAR","name":"String","ofType":null},"isDe
precated":false,"deprecationReason":null}],"inputFields":null,"interfaces":[],"enumValues":null,"pos
sibleTypes":null},{"kind":"OBJECT","name":"__EnumValue","description":"One possible value for a give
n Enum. Enum values are unique values, not a placeholder for a string or numeric value. However an E
num value is returned in a JSON response as a string.","specifiedByURL":null,"isOneOf":null,"fields"
:[{"name":"name","description":null,"args":[],"type":{"kind":"NON_NULL","name":null,"ofType":{"name"
:"String","kind":"SCALAR","ofType":null}},"isDeprecated":false,"deprecationReason":null},{"name":"de
scription","description":null,"args":[],"type":{"kind":"SCALAR","name":"String","ofType":null},"isDe
precated":false,"deprecationReason":null},{"name":"isDeprecated","description":null,"args":[],"type"
:{"kind":"NON_NULL","name":null,"ofType":{"name":"Boolean","kind":"SCALAR","ofType":null}},"isDeprec
ated":false,"deprecationReason":null},{"name":"deprecationReason","description":null,"args":[],"type
":{"kind":"SCALAR","name":"String","ofType":null},"isDeprecated":false,"deprecationReason":null}],"i
nputFields":null,"interfaces":[],"enumValues":null,"possibleTypes":null},{"kind":"OBJECT","name":"__
Directive","description":"A Directive provides a way to describe alternate runtime execution and typ
e validation behavior in a GraphQL document.\n\nIn some cases, you need to provide options to alter 
GraphQL's execution behavior in ways field arguments will not suffice, such as conditionally includi
ng or skipping a field. Directives provide this by describing additional information to the executor
.","specifiedByURL":null,"isOneOf":null,"fields":[{"name":"name","description":null,"args":[],"type"
:{"kind":"NON_NULL","name":null,"ofType":{"name":"String","kind":"SCALAR","ofType":null}},"isDepreca
ted":false,"deprecationReason":null},{"name":"description","description":null,"args":[],"type":{"kin
d":"SCALAR","name":"String","ofType":null},"isDeprecated":false,"deprecationReason":null},{"name":"i
sRepeatable","description":null,"args":[],"type":{"kind":"NON_NULL","name":null,"ofType":{"name":"Bo
olean","kind":"SCALAR","ofType":null}},"isDeprecated":false,"deprecationReason":null},{"name":"locat
ions","description":null,"args":[],"type":{"kind":"NON_NULL","name":null,"ofType":{"name":null,"kind
":"LIST","ofType":{"name":null,"kind":"NON_NULL","ofType":{"name":"__DirectiveLocation","kind":"ENUM
","ofType":null}}}},"isDeprecated":false,"deprecationReason":null},{"name":"args","description":null
,"args":[{"name":"includeDeprecated","description":null,"type":{"kind":"NON_NULL","name":null,"ofTyp
e":{"name":"Boolean","kind":"SCALAR","ofType":null}},"defaultValue":"false","isDeprecated":false,"de
precationReason":null}],"type":{"kind":"NON_NULL","name":null,"ofType":{"name":null,"kind":"LIST","o
fType":{"name":null,"kind":"NON_NULL","ofType":{"name":"__InputValue","kind":"OBJECT","ofType":null}
}}},"isDeprecated":false,"deprecationReason":null},{"name":"isDeprecated","description":null,"args":
[],"type":{"kind":"NON_NULL","name":null,"ofType":{"name":"Boolean","kind":"SCALAR","ofType":null}},
"isDeprecated":false,"deprecationReason":null},{"name":"deprecationReason","description":null,"args"
:[],"type":{"kind":"SCALAR","name":"String","ofType":null},"isDeprecated":false,"deprecationReason":
null}],"inputFields":null,"interfaces":[],"enumValues":null,"possibleTypes":null},{"kind":"ENUM","na
me":"__DirectiveLocation","description":"A Directive can be adjacent to many parts of the GraphQL la
nguage, a __DirectiveLocation describes one such possible adjacencies.","specifiedByURL":null,"isOne
Of":null,"fields":null,"inputFields":null,"interfaces":null,"enumValues":[{"name":"QUERY","descripti
on":"Location adjacent to a query operation.","isDeprecated":false,"deprecationReason":null},{"name"
:"MUTATION","description":"Location adjacent to a mutation operation.","isDeprecated":false,"depreca
tionReason":null},{"name":"SUBSCRIPTION","description":"Location adjacent to a subscription operatio
n.","isDeprecated":false,"deprecationReason":null},{"name":"FIELD","description":"Location adjacent 
to a field.","isDeprecated":false,"deprecationReason":null},{"name":"FRAGMENT_DEFINITION","descripti
on":"Location adjacent to a fragment definition.","isDeprecated":false,"deprecationReason":null},{"n
ame":"FRAGMENT_SPREAD","description":"Location adjacent to a fragment spread.","isDeprecated":false,
"deprecationReason":null},{"name":"INLINE_FRAGMENT","description":"Location adjacent to an inline fr
agment.","isDeprecated":false,"deprecationReason":null},{"name":"VARIABLE_DEFINITION","description":
"Location adjacent to an operation variable definition.","isDeprecated":false,"deprecationReason":nu
ll},{"name":"FRAGMENT_VARIABLE_DEFINITION","description":"Location adjacent to a fragment variable d
efinition.","isDeprecated":false,"deprecationReason":null},{"name":"SCHEMA","description":"Location 
adjacent to a schema definition.","isDeprecated":false,"deprecationReason":null},{"name":"SCALAR","d
escription":"Location adjacent to a scalar definition.","isDeprecated":false,"deprecationReason":nul
l},{"name":"OBJECT","description":"Location adjacent to an object type definition.","isDeprecated":f
alse,"deprecationReason":null},{"name":"FIELD_DEFINITION","description":"Location adjacent to a fiel
d definition.","isDeprecated":false,"deprecationReason":null},{"name":"ARGUMENT_DEFINITION","descrip
tion":"Location adjacent to an argument definition.","isDeprecated":false,"deprecationReason":null},
{"name":"INTERFACE","description":"Location adjacent to an interface definition.","isDeprecated":fal
se,"deprecationReason":null},{"name":"UNION","description":"Location adjacent to a union definition.
","isDeprecated":false,"deprecationReason":null},{"name":"ENUM","description":"Location adjacent to 
an enum definition.","isDeprecated":false,"deprecationReason":null},{"name":"ENUM_VALUE","descriptio
n":"Location adjacent to an enum value definition.","isDeprecated":false,"deprecationReason":null},{
"name":"INPUT_OBJECT","description":"Location adjacent to an input object type definition.","isDepre
cated":false,"deprecationReason":null},{"name":"INPUT_FIELD_DEFINITION","description":"Location adja
cent to an input object field definition.","isDeprecated":false,"deprecationReason":null},{"name":"D
IRECTIVE_DEFINITION","description":"Location adjacent to a directive definition.","isDeprecated":fal
se,"deprecationReason":null}],"possibleTypes":null}],"directives":[{"name":"include","description":"
Directs the executor to include this field or fragment only when the `if` argument is true.","isRepe
atable":false,"isDeprecated":false,"deprecationReason":null,"locations":["FIELD","FRAGMENT_SPREAD","
INLINE_FRAGMENT"],"args":[{"name":"if","description":"Included when true.","type":{"kind":"NON_NULL"
,"name":null,"ofType":{"name":"Boolean","kind":"SCALAR","ofType":null}},"defaultValue":null,"isDepre
cated":false,"deprecationReason":null}]},{"name":"skip","description":"Directs the executor to skip 
this field or fragment when the `if` argument is true.","isRepeatable":false,"isDeprecated":false,"d
eprecationReason":null,"locations":["FIELD","FRAGMENT_SPREAD","INLINE_FRAGMENT"],"args":[{"name":"if
","description":"Skipped when true.","type":{"kind":"NON_NULL","name":null,"ofType":{"name":"Boolean
","kind":"SCALAR","ofType":null}},"defaultValue":null,"isDeprecated":false,"deprecationReason":null}
]},{"name":"deprecated","description":"Marks an element of a GraphQL schema as no longer supported."
,"isRepeatable":false,"isDeprecated":false,"deprecationReason":null,"locations":["FIELD_DEFINITION",
"ARGUMENT_DEFINITION","INPUT_FIELD_DEFINITION","ENUM_VALUE","DIRECTIVE_DEFINITION"],"args":[{"name":
"reason","description":"Explains why this element was deprecated, usually also including a suggestio
n for how to access supported similar data. Formatted using the Markdown syntax, as specified by [Co
mmonMark](https://commonmark.org/).","type":{"kind":"NON_NULL","name":null,"ofType":{"name":"String"
,"kind":"SCALAR","ofType":null}},"defaultValue":"\"No longer supported\"","isDeprecated":false,"depr
ecationReason":null}]},{"name":"specifiedBy","description":"Exposes a URL that specifies the behavio
r of this scalar.","isRepeatable":false,"isDeprecated":false,"deprecationReason":null,"locations":["
SCALAR"],"args":[{"name":"url","description":"The URL that specifies the behavior of this scalar.","
type":{"kind":"NON_NULL","name":null,"ofType":{"name":"String","kind":"SCALAR","ofType":null}},"defa
ultValue":null,"isDeprecated":false,"deprecationReason":null}]},{"name":"oneOf","description":"Indic
ates exactly one field must be supplied and this field must not be `null`.","isRepeatable":false,"is
Deprecated":false,"deprecationReason":null,"locations":["INPUT_OBJECT"],"args":[]}]}}}
]==]

local function decode(text)
    local roots = assert(jsonparse.parse((text:gsub("\n", ""))))
    return checks.value_of(roots[1])
end

local schema = assert(gs.read(decode(INTROSPECTION)))

-- the roots by their names in the schema
assert(schema.roots.query == "Root" and schema.roots.mutation == "Change")
assert(schema.roots.subscription == nil)
-- no types of the introspection
for _, name in ipairs(schema.names) do
    assert(name:sub(1, 2) ~= "__", name)
end
assert(schema.types.Order ~= nil and schema.types.Thing.kind == "UNION")

-- the response, its data or __schema alone read the same
assert(gs.read(decode(INTROSPECTION)).types.Order ~= nil)
local _, err = gs.read({ errors = { { message = "introspection is off" } } })
assert(err == "introspection is off", err)
_, err = gs.read({ data = {} })
assert(err == "no __schema with types in it", err)

-- the references of types
local orders
for _, f in ipairs(schema.types.Root.fields) do
    if f.name == "orders" then
        orders = f
    end
end
assert(gs.type_text(orders.type) == "[Order!]!" and gs.named(orders.type) == "Order")

-- the rows of the tree
local rows = gs.rows(schema)
local by = {}
for _, r in ipairs(rows) do
    assert(by[r.id] == nil, "twice: " .. r.id)
    by[r.id] = r
end
assert(rows[1].id == "r:Root" and rows[1].info == "query")
assert(by["f:Root.orders"].label == "orders" and by["f:Root.orders"].icon == "call" and by["f:Root.orders"].info == "[Order!]!")
assert(by["f:Root.orders"].parent == "r:Root")
-- a field opens to its arguments and to the type it gives
assert(by["a:Root.orders.first"].label == "first:" and by["a:Root.orders.first"].info == "Int")
assert(by["a:Root.orders.status"].label == "status: PAID" and by["a:Root.orders.status"].parent == "f:Root.orders")
assert(by["l:Root.orders"].label == "\u{2192} Order" and by["l:Root.orders"].info == "object")
assert(by["f:Order.id"].label == "id" and by["l:Order.id"] == nil)
assert(by["l:Order.status"].info == "enum")
assert(by["f:Order.id"].icon == "field" and by["t:Order"].icon == "object")
assert(by["r:Change"].info == "mutation")
assert(by["t:Order"].parent == "g:Objects" and by["t:Order"].info == "object")
assert(by["f:Order.legacyId"].deprecated == true and by["f:Order.id"].deprecated == false)
assert(by["v:OrderStatus.NEW"].deprecated == true and by["v:OrderStatus.PAID"].deprecated == false)
assert(by["i:OrderFilter.limit"].info == "Int" and by["t:OrderFilter"].info == "input object")
assert(by["p:Thing.Order"] ~= nil and by["t:Node"].parent == "g:Interfaces")
assert(by["t:Date"].parent == "g:Scalars" and by["t:String"] ~= nil)
assert(by["d:deprecated"].parent == "g:Directives")
-- the root types are at the top alone
assert(by["t:Root"] == nil and by["t:Change"] == nil)

-- SDL
assert(gs.sdl(schema, "Order") == table.concat({
    '"An order"',
    "type Order implements Node {",
    "  id: ID!",
    '  "The buyer of the order"',
    "  customer: Customer!",
    '  legacyId: Int @deprecated(reason: "use id")',
    "  status: OrderStatus",
    "}",
    "",
}, "\n"), gs.sdl(schema, "Order"))
assert(gs.sdl(schema, "Root"):find("orders(first: Int, status: OrderStatus = PAID): [Order!]!", 1, true))
assert(gs.sdl(schema, "Thing") == "union Thing = Order | Customer\n", gs.sdl(schema, "Thing"))
assert(gs.sdl(schema, "OrderStatus"):find("  NEW @deprecated\n", 1, true))
assert(gs.sdl(schema, "OrderFilter"):find("  limit: Int = 10\n", 1, true))
assert(gs.sdl(schema, "Date") == 'scalar Date @specifiedBy(url: "https://tools.ietf.org/html/rfc3339")\n',
    gs.sdl(schema, "Date"))
assert(gs.sdl(schema, "Nope") == nil)

-- the type of a row, and what a field puts into a query
assert(gs.type_of_row(schema, "f:Root.orders") == "Order")
assert(gs.type_of_row(schema, "l:Root.orders") == "Order")
assert(gs.type_of_row(schema, "a:Root.orders.status") == "OrderStatus")
assert(gs.type_of_row(schema, "t:Order") == "Order" and gs.type_of_row(schema, "g:Objects") == nil)
assert(gs.insertion(schema, "f:Root.orders") == "orders {  }")
assert(gs.insertion(schema, "f:Root.order") == "order(id: ) {  }")
assert(gs.insertion(schema, "f:Order.id") == "id")
assert(gs.insertion(schema, "f:Root.node") == "node(id: ) {  }")
assert(gs.insertion(schema, "t:Order") == nil)

-- the query of introspection reads as GraphQL, its operation and its three fragments
local gq = require("gqlfile")
for _, full in ipairs({ true, false }) do
    local p, perr = gq.parse(gs.query(full))
    assert(p ~= nil, perr and (perr.line .. ": " .. perr.message))
    assert(#p.defs == 4 and p.defs[1].name == "IntrospectionQuery", #p.defs)
    local frags = assert(gq.fragments({ { parsed = p } }))
    assert(#assert(gq.closure(p.defs[1], frags)) == 3)
end

-- the query of introspection, with the fields of 2021 or without them
assert(gs.query(true):find("specifiedByURL", 1, true) and gs.query(true):find("isRepeatable", 1, true))
assert(not gs.query(false):find("specifiedByURL", 1, true) and not gs.query(false):find("isRepeatable", 1, true))

return true
